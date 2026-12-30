/*
 * CLike's syntax tree (ASTNodeClike) to the shared PSCAL AST.
 *
 * The checker has given every expression its C type, and this pass writes out what C does without
 * saying so: a value that changes type on its way to a parameter, a result or a variable, an array's
 * name that stands for a pointer, a truth value used as a number. Every node made here carries its
 * type (var_type, and type_def for a pointer, an array or a struct), so annotateTypes() has nothing
 * left to work out.
 *
 *  - for (init; cond; step) body   is { init; while (cond) body } with the step in the loop's `extra`,
 *    where `continue` finds it.
 *  - switch                        is an AST_CASE marked AST_CASE_C_SWITCH, whose branches fall through.
 *  - do body while (cond)          is repeat body until not cond.
 *  - x op= v, x++                  are x = x op v, or a compound AST_ASSIGN when finding x has effects
 *    or the value x had before is wanted.
 */

#include "clike/translate.h"
#include "clike/ast.h"
#include "clike/builtins.h"
#include "clike/errors.h"
#include "clike/lexer.h"
#include "clike/parser.h"
#include "clike/semantics.h"
#include "ast/ast.h"
#include "common/stack_guard.h"
#include "core/types.h"
#include "core/utils.h"
#include "core/globals.h"
#include "symbol/symbol.h"

#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- Nodes ----

static AST *mk(ASTNodeType type, TokenType token_type, const char *text, int line) {
    Token *token = newToken(token_type, text, line, 0);
    AST *n = newASTNode(type, token);
    freeToken(token);
    return n;
}

static AST *mkBare(ASTNodeType type) {
    return newASTNode(type, NULL);
}

// A block that shares the scope it is in: what it declares is seen after it.
static AST *mkGroup(void) {
    AST *group = mkBare(AST_COMPOUND);
    group->is_global_scope = true;
    return group;
}

static void unsupported(const ClikeToken *at, const char *what) {
    fprintf(stderr, "Type error: %s at %s\n", what, pscalPlaceName(at->line, at->column));
    clike_error_count++;
}

/* The VM's name for a declared variable, parameter, field or function. It ignores case and C doesn't,
 * so a name that would be mistaken for another one carries a number (semantics.c). */
static void vmName(const ASTNodeClike *decl, char *buffer, size_t size) {
    int length = decl->token.length;
    if (decl->name_tag) {
        snprintf(buffer, size, "%.*s__c%d", length, decl->token.lexeme, decl->name_tag);
    } else {
        snprintf(buffer, size, "%.*s", length, decl->token.lexeme);
    }
}

// ---- Types ----

/* The VM's name for a struct: "struct Name", which no variable or function can have. A number tells
 * apart two that differ only by case. */
static void recordName(const ClikeStruct *record, char *buffer, size_t size) {
    int same = 0;
    for (const ClikeStruct *s = record->next; s; s = s->next) {
        if (strcasecmp(s->name, record->name) == 0) same++;
    }
    if (same) snprintf(buffer, size, "struct %s__c%d", record->name, same + 1);
    else snprintf(buffer, size, "struct %s", record->name);
}

static AST *scalarTypeNode(const ClikeType *t, int line) {
    if (t->base == TYPE_RECORD && t->record) {
        char name[MAX_SYMBOL_LENGTH];
        recordName(t->record, name, sizeof(name));
        AST *node = mk(AST_TYPE_REFERENCE, TOKEN_IDENTIFIER, name, line);
        node->var_type = TYPE_RECORD;
        return node;
    }
    AST *node = mk(AST_TYPE_IDENTIFIER, TOKEN_IDENTIFIER, varTypeToString(t->base), line);
    node->var_type = t->base;
    return node;
}

static AST *number(long long value, VarType type, int line);

// Asked by the functions that a program's nesting goes through. The code generator reports it.
static bool noRoom(int line) {
    if (!pscalStackLow()) return false;
    astNoteTooDeep(line);
    return true;
}

static AST *typeNode(const ClikeType *t, int line) { // At most three levels: an array of pointers to arrays
    if (t->dims > 0 && !t->whole) {
        AST *array = mkBare(AST_ARRAY_TYPE);
        array->var_type = TYPE_ARRAY;
        ClikeType element = *t;
        element.dims = 0;
        setRight(array, typeNode(&element, line));
        for (int i = 0; i < t->dims && t->dim[i] > 0; i++) { // Without bounds: sized when the program runs
            AST *range = mkBare(AST_SUBRANGE);
            setLeft(range, number(0, TYPE_INT64, line));
            setRight(range, number(t->dim[i] - 1, TYPE_INT64, line));
            addChild(array, range);
        }
        return array;
    }
    if (t->pointer || t->whole) {
        ClikeType target = *t;
        if (t->whole) target.whole = false;
        else target.pointer = false;
        AST *pointer = mkBare(AST_POINTER_TYPE);
        pointer->var_type = TYPE_POINTER;
        setRight(pointer, typeNode(&target, line));
        return pointer;
    }
    return scalarTypeNode(t, line);
}

// One type node for each type in use, for the type_def of expressions, which no node owns.
typedef struct SharedType {
    ClikeType type;
    AST *node;
    struct SharedType *next;
} SharedType;

static PSCAL_THREAD_LOCAL SharedType *sharedTypes = NULL;
static PSCAL_THREAD_LOCAL const ASTNodeClike *currentFunction = NULL;

static AST *sharedTypeNode(const ClikeType *t) {
    for (SharedType *s = sharedTypes; s; s = s->next) {
        if (clikeSameType(&s->type, t)) return s->node;
    }
    SharedType *s = (SharedType *)malloc(sizeof(SharedType));
    if (!s) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
    *s = (SharedType){*t, typeNode(t, 0), sharedTypes};
    sharedTypes = s;
    return s->node;
}

void clikeResetTranslateState(void) {
    while (sharedTypes) {
        SharedType *next = sharedTypes->next;
        freeAST(sharedTypes->node);
        free(sharedTypes);
        sharedTypes = next;
    }
    currentFunction = NULL;
}

static AST *typed(AST *n, const ClikeType *t) {
    n->var_type = clikeTypeVar(t);
    if (n->var_type == TYPE_POINTER || n->var_type == TYPE_ARRAY || n->var_type == TYPE_RECORD) {
        n->type_def = sharedTypeNode(t);
    }
    return n;
}

static bool isArray(const ClikeType *t) {
    return t->dims > 0 && !t->whole;
}

static bool isAddress(const ClikeType *t) {
    return clikeIsPointer(t) || isArray(t);
}

static bool isNumber(const ClikeType *t) {
    return clikeIsInt(t) || clikeIsReal(t);
}

static bool isUnsigned(VarType t) {
    return t == TYPE_BYTE || t == TYPE_WORD || t == TYPE_UINT8 || t == TYPE_UINT16 || t == TYPE_UINT32 || t == TYPE_UINT64 ||
           t == TYPE_CHAR || t == TYPE_BOOLEAN;
}

static int bitsOf(VarType t) {
    switch (t) {
        case TYPE_BOOLEAN: return 1;
        case TYPE_CHAR:
        case TYPE_BYTE:
        case TYPE_UINT8:
        case TYPE_INT8: return 8;
        case TYPE_WORD:
        case TYPE_UINT16:
        case TYPE_INT16: return 16;
        case TYPE_INT32:
        case TYPE_UINT32: return 32;
        default: return 64;
    }
}

// Whether every value of the whole-number type `from` is one of `to`.
static bool widens(VarType from, VarType to) {
    if (isUnsigned(from)) return bitsOf(from) < bitsOf(to) || (bitsOf(from) == bitsOf(to) && isUnsigned(to));
    return !isUnsigned(to) && bitsOf(from) <= bitsOf(to);
}

// ---- Constants ----

static AST *number(long long value, VarType type, int line) {
    char text[32];
    snprintf(text, sizeof(text), type == TYPE_UINT64 ? "%llu" : "%lld", value);
    AST *n = mk(AST_NUMBER, TOKEN_INTEGER_CONST, text, line);
    n->var_type = type;
    n->i_val = (int)value;
    return n;
}

static AST *realNumber(long double value, VarType type, int line) {
    char text[64];
    if (type != TYPE_LONG_DOUBLE) value = type == TYPE_FLOAT ? (float)value : (double)value;
    snprintf(text, sizeof(text), "%.*Lg", type == TYPE_LONG_DOUBLE ? LDBL_DECIMAL_DIG : 17, value);
    AST *n = mk(AST_NUMBER, TOKEN_REAL_CONST, text, line);
    n->var_type = type;
    return n;
}

// Text that may hold NULs; typed TYPE_CHAR it is the one character.
static AST *textNode(const char *text, int length, VarType type, int line) {
    Token *token = newToken(TOKEN_STRING_CONST, "", line, 0);
    char *copy = (char *)malloc((size_t)length + 1);
    if (!copy) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
    memcpy(copy, text, (size_t)length);
    copy[length] = '\0';
    free(token->value);
    token->value = copy;
    token->length = (size_t)length;
    AST *n = newASTNode(AST_STRING, token);
    freeToken(token);
    n->var_type = type;
    n->i_val = length;
    return n;
}

static AST *charNode(long long value, int line) {
    char c = (char)value;
    return textNode(&c, 1, TYPE_CHAR, line);
}

static AST *constant(long long value, VarType type, int line) {
    return type == TYPE_CHAR ? charNode(value, line) : number(value, type, line);
}

static AST *truth(bool value, int line) {
    AST *n = mk(AST_BOOLEAN, value ? TOKEN_TRUE : TOKEN_FALSE, value ? "true" : "false", line);
    n->var_type = TYPE_BOOLEAN;
    n->i_val = value;
    return n;
}

static AST *nil(void) {
    AST *n = mkBare(AST_NIL);
    n->var_type = TYPE_NIL;
    return n;
}

// ---- Calls to the VM's own functions ----

static AST *call(const char *name, AST *a, AST *b, VarType type, int line) {
    AST *n = mk(AST_PROCEDURE_CALL, TOKEN_IDENTIFIER, name, line);
    addChild(n, a);
    if (b) addChild(n, b);
    n->var_type = type;
    return n;
}

static AST *ordinalOf(AST *x, int line) {
    return call("ord", x, NULL, TYPE_INT32, line);
}

// A whole number cut to `type`'s width.
static AST *wrapped(AST *x, VarType type, int line) {
    if (type == TYPE_CHAR) return call("tochar", x, NULL, TYPE_CHAR, line);
    if (type == TYPE_BYTE) return call("tobyte", x, NULL, TYPE_BYTE, line);
    return call("__pascal_to_ordinal", x, number(type, TYPE_INT32, line), type, line);
}

static AST *addressOf(AST *x, const ClikeType *type) {
    AST *n = mkBare(AST_ADDR_OF);
    setLeft(n, x);
    n->var_type = TYPE_POINTER;
    if (type) typed(n, type);
    return n;
}

// ---- Expressions ----

// Where a value goes. The VM converts some numbers by itself: any number for a variable that has a
// type, a real for a parameter or a result.
typedef enum { TO_VALUE, TO_CALL, TO_CELL, TO_VARIABLE } Sink;

static AST *xExpr(ASTNodeClike *n);
static AST *xAs(ASTNodeClike *n, const ClikeType *to, Sink sink);
static AST *xPointer(ASTNodeClike *n, const ClikeType *to);
static AST *xText(ASTNodeClike *n);

static bool hasEffect(const ASTNodeClike *n) {
    if (!n || clikeNoRoomFor(n) || n->type == TCAST_SIZEOF) return false;
    if (n->type == TCAST_ASSIGN || n->type == TCAST_CALL || n->type == TCAST_THREAD_SPAWN || n->type == TCAST_THREAD_JOIN) {
        return true;
    }
    if (hasEffect(n->left) || hasEffect(n->right) || hasEffect(n->third)) return true;
    for (int i = 0; i < n->child_count; i++) {
        if (hasEffect(n->children[i])) return true;
    }
    return false;
}

static bool isOneCharText(const ASTNodeClike *n) {
    return n->type == TCAST_STRING && n->token.length == 1;
}

static AST *convert(AST *x, VarType from, VarType to, Sink sink, int line) {
    if (from == to) return x;
    if (isRealType(to)) {
        if (sink != TO_VALUE && from != TYPE_CHAR && from != TYPE_BOOLEAN) return x;
        if (to == TYPE_LONG_DOUBLE && isRealType(from)) return x;
        return call(to == TYPE_FLOAT ? "tofloat" : "todouble", x, NULL, to == TYPE_FLOAT ? TYPE_FLOAT : TYPE_DOUBLE, line);
    }
    if (isRealType(from)) {
        if (to == TYPE_INT32) return call("toint", x, NULL, TYPE_INT32, line);
        x = call("trunc", x, NULL, TYPE_INT64, line);
        if (to == TYPE_INT64) return x;
        from = TYPE_INT64;
    }
    // Only the VM's own unsigned 64-bit value is computed with as one. A call checks a small type by name.
    bool named = to == TYPE_UINT64 || (sink == TO_CALL && to != TYPE_INT32 && to != TYPE_INT64);
    if (from == TYPE_BOOLEAN || from == TYPE_CHAR) {
        if (sink == TO_VARIABLE && (to == TYPE_INT32 || to == TYPE_INT64)) return x;
        if (to == TYPE_CHAR || to == TYPE_BYTE) return wrapped(x, to, line);
        x = ordinalOf(x, line);
        return named && sink != TO_VARIABLE && sink != TO_CELL ? wrapped(x, to, line) : x;
    }
    if (sink == TO_VARIABLE || sink == TO_CELL) return x; // A cell cuts it to its width
    if (widens(from, to) && to != TYPE_UINT64 && !(sink == TO_CALL && to == TYPE_CHAR)) return x;
    return wrapped(x, to, line);
}

static TokenType operatorToken(ClikeTokenType op, bool ints, const char **text) {
    switch (op) {
        case CLIKE_TOKEN_PLUS: *text = "+"; return TOKEN_PLUS;
        case CLIKE_TOKEN_MINUS: *text = "-"; return TOKEN_MINUS;
        case CLIKE_TOKEN_STAR: *text = "*"; return TOKEN_MUL;
        case CLIKE_TOKEN_SLASH: *text = ints ? "div" : "/"; return ints ? TOKEN_INT_DIV : TOKEN_SLASH;
        case CLIKE_TOKEN_PERCENT: *text = "mod"; return TOKEN_MOD;
        case CLIKE_TOKEN_BIT_AND: *text = "and"; return TOKEN_AND;
        case CLIKE_TOKEN_BIT_OR: *text = "or"; return TOKEN_OR;
        case CLIKE_TOKEN_BIT_XOR: *text = "xor"; return TOKEN_XOR;
        case CLIKE_TOKEN_SHL: *text = "shl"; return TOKEN_SHL;
        case CLIKE_TOKEN_SHR: *text = "shr"; return TOKEN_SHR;
        case CLIKE_TOKEN_EQUAL_EQUAL: *text = "="; return TOKEN_EQUAL;
        case CLIKE_TOKEN_BANG_EQUAL: *text = "<>"; return TOKEN_NOT_EQUAL;
        case CLIKE_TOKEN_LESS: *text = "<"; return TOKEN_LESS;
        case CLIKE_TOKEN_LESS_EQUAL: *text = "<="; return TOKEN_LESS_EQUAL;
        case CLIKE_TOKEN_GREATER: *text = ">"; return TOKEN_GREATER;
        case CLIKE_TOKEN_GREATER_EQUAL: *text = ">="; return TOKEN_GREATER_EQUAL;
        case CLIKE_TOKEN_AND_AND: *text = "and"; return TOKEN_AND;
        default: *text = "or"; return TOKEN_OR;
    }
}

static AST *binary(ClikeTokenType op, bool ints, AST *left, AST *right, VarType type, int line) {
    const char *text;
    TokenType token = operatorToken(op, ints, &text);
    AST *n = mk(AST_BINARY_OP, token, text, line);
    setLeft(n, left);
    setRight(n, right);
    n->var_type = type;
    return n;
}

// The whole-number constant `n` as one of a real type, rounded once.
static AST *wholeAsReal(long long value, const ASTNodeClike *n, VarType type, int line) {
    bool isUint64 = n->ctype.base == TYPE_UINT64;
    if (type == TYPE_FLOAT) return realNumber(isUint64 ? (float)(unsigned long long)value : (float)value, type, line);
    return realNumber(isUint64 ? (double)(unsigned long long)value : (double)value, type, line);
}

static AST *xOperation(ASTNodeClike *n, ClikeTokenType op, bool *wide);
static AST *xMinusOrNot(ASTNodeClike *n, bool *wide);

/* The VM computes an unsigned int in 64 bits. Sums and the like only need their last 32 bits, so
 * inside one the cut to 32 bits waits until the end: *wide says the value still needs it. */
static AST *xUncut(ASTNodeClike *n, bool *wide) {
    *wide = false;
    if (noRoom(n->token.line)) return mkBare(AST_NOOP);
    long long value;
    if (n->ctype.base != TYPE_UINT32 || !clikeIsInt(&n->ctype) || clikeConstValue(n, &value)) return xExpr(n);
    if (n->type == TCAST_BINOP) return xOperation(n, n->token.type, wide);
    if (n->type == TCAST_UNOP) return xMinusOrNot(n, wide);
    return xExpr(n);
}

static bool isNegativeCapable(const ASTNodeClike *n) {
    return !isUnsigned(n->var_type);
}

// An operand of arithmetic in the type C computes it in. With `exact`, its value is what counts, and
// not only its last bits.
static AST *xOperand(ASTNodeClike *n, VarType type, bool exact, bool *wide) {
    long long value;
    int line = n->token.line;
    *wide = false;
    if (noRoom(line)) return mkBare(AST_NOOP);
    if (clikeConstValue(n, &value)) {
        return isRealType(type) ? wholeAsReal(value, n, type, line) : number(clikeWrapToType(value, type), type, line);
    }
    AST *x = exact || type != TYPE_UINT32 ? xExpr(n) : xUncut(n, wide);
    if (n->var_type == TYPE_BOOLEAN) return ordinalOf(x, line);
    if ((type == TYPE_UINT32 || type == TYPE_UINT64) && isNegativeCapable(n)) {
        if (exact) return wrapped(x, type, line);
        *wide = true;
    }
    return x;
}

// A whole number compared with a real is made one first, which can round it: 16777217 == 16777216.0f
static AST *rounded(AST *x, const ASTNodeClike *n, VarType type, int line) {
    int digits = type == TYPE_FLOAT ? 24 : 53;
    if (!isRealType(type) || isRealType(x->var_type) || !clikeIsInt(&n->ctype) || bitsOf(n->ctype.base) <= digits) return x;
    return convert(x, x->var_type, type, TO_VALUE, line);
}

static AST *xCompare(ASTNodeClike *n) {
    ASTNodeClike *l = n->left, *r = n->right;
    ClikeTokenType op = n->token.type;
    const ClikeType *a = &l->ctype, *b = &r->ctype;
    int line = n->token.line;
    AST *left, *right;
    bool wide;
    if (isNumber(a) && isNumber(b)) {
        if (l->var_type == TYPE_CHAR && r->var_type == TYPE_CHAR) {
            left = xExpr(l);
            right = xExpr(r);
        } else {
            VarType type = clikeCommonType(a->base, b->base);
            left = rounded(xOperand(l, type, true, &wide), l, type, line);
            right = rounded(xOperand(r, type, true, &wide), r, type, line);
        }
    } else if (isOneCharText(r) && clikeIsInt(a)) {
        left = xExpr(l);
        right = constant((unsigned char)r->token.lexeme[0], l->var_type == TYPE_CHAR ? TYPE_CHAR : TYPE_INT32, line);
    } else if (isOneCharText(l) && clikeIsInt(b)) {
        left = constant((unsigned char)l->token.lexeme[0], r->var_type == TYPE_CHAR ? TYPE_CHAR : TYPE_INT32, line);
        right = xExpr(r);
    } else if (clikeIsText(a) || clikeIsText(b)) {
        left = clikeIsNull(l) ? xPointer(l, NULL) : xText(l);
        right = clikeIsNull(r) ? xPointer(r, NULL) : xText(r);
    } else if (isAddress(a) || isAddress(b)) {
        left = isAddress(a) || clikeIsNull(l) ? xPointer(l, NULL) : xExpr(l);
        right = isAddress(b) || clikeIsNull(r) ? xPointer(r, NULL) : xExpr(r);
    } else {
        left = xExpr(l);
        right = xExpr(r);
    }
    return binary(op, false, left, right, TYPE_BOOLEAN, line);
}

// `left op right` for arithmetic, where n is the expression or the compound assignment.
static AST *xOperation(ASTNodeClike *n, ClikeTokenType op, bool *wide) {
    ASTNodeClike *l = n->left, *r = n->right;
    ClikeType type = clikeOperatorType(n, op);
    int line = n->token.line;
    *wide = false;
    if (clikeIsText(&type)) return typed(binary(op, false, xText(l), xText(r), TYPE_UNICODE_STRING, line), &type);
    if (isAddress(&l->ctype) || isAddress(&r->ctype)) {
        ClikeType count = clikeScalar(TYPE_INT64);
        AST *left = isAddress(&l->ctype) ? xPointer(l, NULL) : xAs(l, &count, TO_VALUE);
        AST *right = isAddress(&r->ctype) ? xPointer(r, NULL) : xAs(r, &count, TO_VALUE);
        return typed(binary(op, false, left, right, TYPE_POINTER, line), &type);
    }

    bool ints = !isRealType(type.base);
    bool shift = op == CLIKE_TOKEN_SHL || op == CLIKE_TOKEN_SHR;
    bool bits = op == CLIKE_TOKEN_BIT_AND || op == CLIKE_TOKEN_BIT_OR || op == CLIKE_TOKEN_BIT_XOR;
    bool exact = op == CLIKE_TOKEN_SLASH || op == CLIKE_TOKEN_PERCENT || op == CLIKE_TOKEN_SHR;
    bool wide_left, wide_right;
    AST *left = xOperand(l, type.base, exact, &wide_left);
    AST *right = xOperand(r, shift ? clikePromotedType(r->ctype.base) : type.base, exact || shift, &wide_right);
    // The VM gives a shift the wider type of its two sides, and C the left side's
    if (shift && bitsOf(right->var_type) > 32) right = wrapped(right, TYPE_INT32, line);
    // Two characters added are text to the VM
    if (op == CLIKE_TOKEN_PLUS && left->var_type == TYPE_CHAR && right->var_type == TYPE_CHAR) left = ordinalOf(left, line);
    if (type.base == TYPE_UINT32) {
        if (op == CLIKE_TOKEN_BIT_AND) *wide = wide_left && wide_right;
        else if (bits) *wide = wide_left || wide_right;
        else *wide = !exact;
    }
    return binary(op, ints, left, right, type.base, line);
}

// -x, ~x and +x
static AST *xMinusOrNot(ASTNodeClike *n, bool *wide) {
    ASTNodeClike *operand = n->left;
    VarType type = n->ctype.base;
    int line = n->token.line;
    bool is_unsigned = type == TYPE_UINT32 || type == TYPE_UINT64;
    bool uncut;
    AST *x = xOperand(operand, type, false, &uncut);
    *wide = uncut && type == TYPE_UINT32;
    if (n->token.type == CLIKE_TOKEN_TILDE) {
        AST *ones = number(clikeWrapToType(-1, type), type, line);
        return binary(CLIKE_TOKEN_BIT_XOR, true, x, ones, type, line);
    }
    if (n->token.type == CLIKE_TOKEN_MINUS) {
        if (is_unsigned) {
            *wide = type == TYPE_UINT32;
            return binary(CLIKE_TOKEN_MINUS, true, number(0, type, line), x, type, line);
        }
        AST *minus = mk(AST_UNARY_OP, TOKEN_MINUS, "-", line);
        setLeft(minus, x);
        minus->var_type = type;
        return minus;
    }
    return x->var_type == TYPE_CHAR ? ordinalOf(x, line) : x;
}

// A value as the VM tests it: a number as it is, a pointer compared with nil.
static AST *xCond(ASTNodeClike *n) {
    long long value;
    if (clikeConstValue(n, &value)) return truth(value != 0, n->token.line);
    if (isArray(&n->ctype)) return truth(true, n->token.line);
    if (clikeIsPointer(&n->ctype)) {
        return binary(CLIKE_TOKEN_BANG_EQUAL, false, xPointer(n, NULL), nil(), TYPE_BOOLEAN, n->token.line);
    }
    return xExpr(n);
}

static AST *xNot(ASTNodeClike *n) {
    ASTNodeClike *x = n->left;
    int line = n->token.line;
    if (clikeIsPointer(&x->ctype)) {
        return binary(CLIKE_TOKEN_EQUAL_EQUAL, false, xPointer(x, NULL), nil(), TYPE_BOOLEAN, line);
    }
    if (isNumber(&x->ctype) && x->var_type != TYPE_BOOLEAN) {
        AST *zero = x->var_type == TYPE_CHAR ? charNode(0, line)
                    : isRealType(x->var_type) ? realNumber(0.0, x->var_type, line) : number(0, x->var_type, line);
        return binary(CLIKE_TOKEN_EQUAL_EQUAL, false, xExpr(x), zero, TYPE_BOOLEAN, line);
    }
    AST *not = mk(AST_UNARY_OP, TOKEN_NOT, "not", line);
    setLeft(not, xCond(x));
    not->var_type = TYPE_BOOLEAN;
    return not;
}

static AST *xLogical(ASTNodeClike *n) {
    return binary(n->token.type, false, xCond(n->left), xCond(n->right), TYPE_BOOLEAN, n->token.line);
}

static AST *xVariable(const ASTNodeClike *decl, int line) {
    char name[MAX_SYMBOL_LENGTH];
    vmName(decl, name, sizeof(name));
    return typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, name, line), &decl->ctype);
}

static bool isFunction(const ASTNodeClike *n) {
    return n->type == TCAST_IDENTIFIER && n->decl && n->decl->type == TCAST_FUN_DECL;
}

// A function named without calling it. The shared compiler knows its name.
static AST *xFunctionName(const ASTNodeClike *n) {
    char name[MAX_SYMBOL_LENGTH];
    vmName(n->decl, name, sizeof(name));
    return mk(AST_VARIABLE, TOKEN_IDENTIFIER, name, n->token.line);
}

static AST *xIndex(ASTNodeClike *n) {
    ClikeType index = clikeScalar(TYPE_INT64);
    return xAs(n, &index, TO_VALUE);
}

// a[i], with `more` zeros after the indexes that are written.
static AST *xAccess(ASTNodeClike *n, int more) {
    ASTNodeClike *base = n->left;
    int line = n->token.line;
    AST *access = mkBare(AST_ARRAY_ACCESS);
    AST *array = xExpr(base);
    if (base->ctype.whole) {
        ClikeType all = base->ctype;
        all.whole = false;
        AST *target = mkBare(AST_DEREFERENCE);
        setLeft(target, array);
        array = typed(target, &all);
    }
    setLeft(access, array);
    for (int i = 0; i < n->child_count; i++) addChild(access, xIndex(n->children[i]));
    for (int i = 0; i < more; i++) addChild(access, number(0, TYPE_INT64, line));
    ClikeType element = n->ctype;
    if (more) element.dims = 0;
    typed(access, &element);
    if (base->type == TCAST_STRING) {
        // A str counts its characters from 1; a literal is C's, from 0
        AST *index = access->children[0];
        access->children[0] = binary(CLIKE_TOKEN_PLUS, true, index, number(1, TYPE_INT64, line), TYPE_INT64, line);
        access->children[0]->parent = access;
    }
    return access;
}

// The address of an element, which keeps its array and can step through it.
static AST *elementPointer(AST *element, AST *array_address, const ClikeType *type, int line) {
    return typed(call("__pas_element_pointer", addressOf(element, NULL), array_address, TYPE_POINTER, line), type);
}

// The array n, which is all of a variable, a field or what a pointer points to, or a row of one, as a
// pointer to its first element.
static AST *xFirstElement(ASTNodeClike *n) {
    int line = n->token.line;
    ClikeType element = n->ctype;
    element.dims = 0;
    element.whole = false;
    ClikeType type = clikePointerTo(element);
    if (n->ctype.pointer) {
        unsupported(&n->token, "a pointer to a pointer is not supported");
        return nil();
    }
    if (n->type == TCAST_ARRAY_ACCESS && n->left->ctype.dims > 0) {
        ASTNodeClike *all = n->left;
        AST *address = all->ctype.whole ? xExpr(all) : addressOf(xExpr(all), NULL);
        return elementPointer(xAccess(n, n->ctype.dims), address, &type, line);
    }
    AST *access = mkBare(AST_ARRAY_ACCESS);
    setLeft(access, xExpr(n));
    for (int i = 0; i < n->ctype.dims; i++) addChild(access, number(0, TYPE_INT64, line));
    typed(access, &element);
    return elementPointer(access, addressOf(xExpr(n), NULL), &type, line);
}

// A pointer, or what C makes one of: an array's name, text for a char*, NULL. `to` is the type it is
// for, NULL if any will do.
static AST *xPointer(ASTNodeClike *n, const ClikeType *to) {
    const ClikeType *from = &n->ctype;
    int line = n->token.line;
    if (noRoom(line)) return mkBare(AST_NOOP);
    if (clikeIsNull(n)) return nil();
    if (clikeIsText(from)) {
        ClikeType chars = clikePointerTo(clikeScalar(TYPE_CHAR));
        return typed(call("__pas_to_pchar", xExpr(n), number(1, TYPE_INT32, line), TYPE_POINTER, line), &chars);
    }
    if (isArray(from)) {
        if (to && to->whole) {
            ClikeType whole = *from;
            whole.whole = true;
            if (n->type == TCAST_ARRAY_ACCESS) {
                unsupported(&n->token, "part of an array cannot be passed for an array with several dimensions");
                return nil();
            }
            return addressOf(xExpr(n), &whole);
        }
        return xFirstElement(n);
    }
    if (from->whole && from->dims == 1 && !(to && to->whole)) {
        if (n->type == TCAST_ADDR) return xFirstElement(n->left);
        ClikeType all = *from;
        all.whole = false;
        AST *array = mkBare(AST_DEREFERENCE);
        setLeft(array, xExpr(n));
        AST *access = mkBare(AST_ARRAY_ACCESS);
        setLeft(access, typed(array, &all));
        addChild(access, number(0, TYPE_INT64, line));
        ClikeType element = all;
        element.dims = 0;
        ClikeType type = clikePointerTo(element);
        return elementPointer(typed(access, &element), xExpr(n), &type, line);
    }
    return xExpr(n);
}

// A str, or what CLike makes one of.
static AST *xText(ASTNodeClike *n) {
    if (clikeIsCharPointer(&n->ctype) || clikeIsCharArray(&n->ctype)) {
        return call("__pas_pchar_to_string", xExpr(n), NULL, TYPE_UNICODE_STRING, n->token.line);
    }
    return xExpr(n);
}

/* n as a value of the type `to`, where C (or a cast) converts it. */
static AST *xAs(ASTNodeClike *n, const ClikeType *to, Sink sink) {
    const ClikeType *from = &n->ctype;
    int line = n->token.line;
    if (clikeIsPointer(to)) {
        AST *x = xPointer(n, to);
        return x->type == AST_NIL ? x : typed(x, to); // The same address, seen as another type
    }
    if (clikeIsText(to)) {
        if (sink != TO_VARIABLE && n->var_type == TYPE_CHAR) {
            long long value;
            if (clikeConstValue(n, &value)) {
                char c = (char)value;
                return textNode(&c, 1, TYPE_STRING, line);
            }
            return binary(CLIKE_TOKEN_PLUS, false, textNode("", 0, TYPE_STRING, line), xExpr(n), TYPE_UNICODE_STRING, line);
        }
        return xText(n);
    }
    if (!isNumber(to)) return xExpr(n);

    if (isOneCharText(n)) {
        long long code = (unsigned char)n->token.lexeme[0];
        return clikeIsReal(to) ? realNumber((double)code, to->base, line) : constant(code, to->base, line);
    }
    if (!isNumber(from)) return xExpr(n); // A function's address in an int
    long long value;
    if (clikeConstValue(n, &value)) {
        if (clikeIsReal(to)) return wholeAsReal(value, n, to->base, line);
        return constant(clikeWrapToType(value, to->base), to->base, line);
    }
    if (n->type == TCAST_NUMBER && clikeIsReal(to)) return realNumber(n->token.float_val, to->base, line);

    bool wide = false;
    bool cuts = to->base == TYPE_UINT32 || (clikeIsInt(to) && bitsOf(to->base) <= 32);
    AST *x = cuts ? xUncut(n, &wide) : xExpr(n);
    if (wide && from->base == to->base) return sink == TO_VARIABLE || sink == TO_CELL ? x : wrapped(x, to->base, line);
    return convert(x, n->var_type, to->base, sink, line);
}

static Sink sinkOf(const ASTNodeClike *target) {
    return target->type == TCAST_IDENTIFIER ? TO_VARIABLE : TO_CELL;
}

static AST *assignment(ASTNodeClike *target, AST *value, int line) {
    AST *n = mk(AST_ASSIGN, TOKEN_ASSIGN, "=", line);
    setLeft(n, xExpr(target));
    setRight(n, value);
    return typed(n, &target->ctype);
}

/* x = v, x op= v, x++. `wanted`: the assignment's value is used. */
static AST *xAssign(ASTNodeClike *n, bool wanted) {
    ASTNodeClike *target = n->left;
    const ClikeType *to = &target->ctype;
    int line = n->token.line;
    ClikeTokenType op = clikeAssignOperator(n->token.type);
    if (op == CLIKE_TOKEN_EQUAL) return assignment(target, xAs(n->right, to, wanted ? TO_VALUE : sinkOf(target)), line);

    ClikeType result = clikeOperatorType(n, op);
    bool before = wanted && n->value_before;
    bool plain_int = target->type == TCAST_IDENTIFIER && (to->base == TYPE_INT32 || to->base == TYPE_INT64) && clikeIsInt(to);
    if (!hasEffect(target) && (!before || plain_int)) {
        bool wide;
        AST *value = xOperation(n, op, &wide);
        if (hasEffect(n->right)) value->i_val = AST_BINARY_RIGHT_FIRST; // total += next() reads total last
        Sink sink = wanted ? TO_VALUE : sinkOf(target);
        if (wide && wanted) value = wrapped(value, TYPE_UINT32, line);
        if (isNumber(to)) value = convert(value, result.base, to->base, sink, line);
        AST *assigned = assignment(target, value, line);
        if (!before) return assigned;
        // The value x had: what x became, without the step
        return binary(op == CLIKE_TOKEN_PLUS ? CLIKE_TOKEN_MINUS : CLIKE_TOKEN_PLUS, true, assigned, number(1, TYPE_INT64, line),
                      to->base, line);
    }

    if (clikeIsInt(to) && isRealType(result.base)) {
        unsupported(&n->token, "a whole number cannot be combined with a real here; split the assignment in two");
        return nil();
    }
    // Finds x once
    bool ints = isNumber(to) && !isRealType(result.base);
    const char *text;
    TokenType token = operatorToken(op, ints, &text);
    AST *compound = mk(AST_ASSIGN, token, text, line);
    setLeft(compound, xExpr(target));
    AST *value;
    if (clikeIsText(to)) {
        value = xText(n->right);
    } else if (isAddress(to)) {
        value = xIndex(n->right);
    } else {
        bool wide;
        bool shift = op == CLIKE_TOKEN_SHL || op == CLIKE_TOKEN_SHR;
        value = xOperand(n->right, shift ? clikePromotedType(n->right->ctype.base) : result.base, true, &wide);
        if (value->var_type == TYPE_CHAR) value = ordinalOf(value, line);
    }
    setRight(compound, value);
    typed(compound, to);
    if (hasEffect(n->right)) compound->i_val = AST_ASSIGN_RIGHT_FIRST;
    if (before) {
        compound->i_val = AST_ASSIGN_VALUE_BEFORE;
        return compound;
    }
    if (!wanted || !isNumber(to)) return compound;
    // The value left is the sum, not yet cut to x's type
    return result.base == to->base && result.base != TYPE_UINT32 ? compound : convert(compound, ints ? TYPE_INT64 : result.base, to->base, TO_VALUE, line);
}

static AST *xMember(ASTNodeClike *n) {
    char name[MAX_SYMBOL_LENGTH];
    int line = n->token.line;
    AST *base = xExpr(n->left);
    if (n->token.type == CLIKE_TOKEN_ARROW) {
        ClikeType record = clikeScalar(TYPE_RECORD);
        record.record = n->left->ctype.record;
        AST *target = mkBare(AST_DEREFERENCE);
        setLeft(target, base);
        base = typed(target, &record);
    }
    vmName(n->right->decl, name, sizeof(name));
    AST *field = mk(AST_FIELD_ACCESS, TOKEN_IDENTIFIER, name, line);
    setLeft(field, base);
    setRight(field, typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, name, line), &n->ctype));
    return typed(field, &n->ctype);
}

static AST *xAddress(ASTNodeClike *n) {
    ASTNodeClike *target = n->left;
    int line = n->token.line;
    if (isFunction(target)) return addressOf(xFunctionName(target), NULL);
    if (target->type == TCAST_DEREF) return xExpr(target->left);
    if (target->type == TCAST_ARRAY_ACCESS) {
        ASTNodeClike *base = target->left;
        if (isArray(&target->ctype)) {
            unsupported(&n->token, "a pointer to a row of an array is not supported");
            return nil();
        }
        if (base->ctype.dims == 0) {
            // &p[i] is p + i
            AST *p = xExpr(base);
            AST *index = xIndex(target->children[0]);
            return typed(binary(CLIKE_TOKEN_PLUS, false, p, index, TYPE_POINTER, line), &base->ctype);
        }
        AST *array = base->ctype.whole ? xExpr(base) : addressOf(xExpr(base), NULL);
        return elementPointer(xExpr(target), array, &n->ctype, line);
    }
    return addressOf(xExpr(target), &n->ctype);
}

// ---- Calls ----

static bool nameIs(const char *name, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (strcasecmp(name, list[i]) == 0) return true;
    }
    return false;
}

#define NAME_IN(name, list) nameIs(name, list, sizeof(list) / sizeof((list)[0]))

// Builtins whose first argument is a variable they set: C passes &x, the VM takes x.
static const char *const kSetsFirst[] = {
    "new", "dispose", "assign", "reset", "rewrite", "append", "close", "rename", "erase", "remove", "setlength",
    "mstreamloadfromfile", "mstreamsavetofile", "mstreamfree"};

// Builtins that take a char* or a char array itself, not the text in it.
static const char *const kTakesChars[] = {
    "printf", "fprintf", "scanf", "readln", "read", "new", "dispose", "getmem", "freemem", "reallocmem", "setlength",
    "fillchar", "move", "blockread", "blockwrite", "low", "high"};

static AST *xBuiltinCall(ASTNodeClike *n) {
    char name[MAX_SYMBOL_LENGTH];
    int line = n->token.line;
    snprintf(name, sizeof(name), "%.*s", n->token.length, n->token.lexeme);
    // scanf(x) reads a line's values into its variables, as readln does, and skips the blanks before a word
    bool scan = strcasecmp(name, "scanf") == 0;
    if (scan && n->child_count > 0 && n->children[0]->type == TCAST_STRING) {
        unsupported(&n->token, "scanf takes no format here: write scanf(x) or scanf(x, y), and the variables' types say what is read");
        return nil();
    }
    bool sets_first = NAME_IN(name, kSetsFirst);
    bool chars = NAME_IN(name, kTakesChars);
    const char *vm_name = scan ? "__scanf" : clikeCanonicalBuiltinName(name);
    if (n->ctype.base == TYPE_INT32 && (strcasecmp(name, "remove") == 0 || strcasecmp(name, "rename") == 0)) {
        vm_name = strcasecmp(name, "remove") == 0 ? "__remove" : "__rename"; // with paths, as in C
        sets_first = false;
    }
    AST *result = mk(AST_PROCEDURE_CALL, TOKEN_IDENTIFIER, vm_name, line);
    for (int i = 0; i < n->child_count; i++) {
        ASTNodeClike *arg = n->children[i];
        AST *x;
        if (arg->type == TCAST_ADDR && !isFunction(arg->left)) {
            x = xExpr(arg->left);
            if (!scan && !(sets_first && i == 0)) x = addressOf(x, NULL);
        } else if (isFunction(arg)) {
            x = xFunctionName(arg);
        } else if (clikeIsNull(arg) && clikeIsPointer(&arg->ctype)) {
            x = nil();
        } else {
            x = chars ? xExpr(arg) : xText(arg);
        }
        addChild(result, x);
    }
    typed(result, &n->ctype);
    result->var_type = n->var_type;
    return result;
}

// A byte passed for an int is a byte inside the function as well, and there it can't become 300
static AST *asArgument(AST *x, const ASTNodeClike *param, int line) {
    if (param && !param->changed) return x;
    if (param && (!clikeIsInt(&param->ctype) || param->ctype.base != TYPE_INT32)) return x;
    switch (x->var_type) {
        case TYPE_BYTE: case TYPE_UINT8: case TYPE_INT8: case TYPE_WORD: case TYPE_UINT16: case TYPE_INT16:
            return wrapped(x, TYPE_INT32, line);
        default:
            return x;
    }
}

static AST *xCall(ASTNodeClike *n) {
    const ASTNodeClike *callee = n->decl;
    if (!callee) return xBuiltinCall(n);
    char name[MAX_SYMBOL_LENGTH];
    vmName(callee, name, sizeof(name));
    AST *result = mk(AST_PROCEDURE_CALL, TOKEN_IDENTIFIER, name, n->token.line);
    for (int i = 0; i < n->child_count; i++) {
        ASTNodeClike *arg = n->children[i];
        if (callee->type == TCAST_FUN_DECL) {
            ASTNodeClike *param = callee->left->children[i];
            addChild(result, asArgument(xAs(arg, &param->ctype, TO_CALL), param, n->token.line));
        } else {
            // Through a variable: the parameters' types aren't known
            ClikeType type = arg->ctype;
            addChild(result, isAddress(&type) ? xPointer(arg, NULL) : asArgument(xAs(arg, &type, TO_VALUE), NULL, n->token.line));
        }
    }
    return typed(result, &n->ctype);
}

static AST *xTernary(ASTNodeClike *n) {
    AST *t = mkBare(AST_TERNARY);
    setLeft(t, xCond(n->left));
    setRight(t, xAs(n->right, &n->ctype, TO_VALUE));
    setExtra(t, xAs(n->third, &n->ctype, TO_VALUE));
    return typed(t, &n->ctype);
}

static AST *xExpr(ASTNodeClike *n) {
    int line = n->token.line;
    if (noRoom(line)) return mkBare(AST_NOOP);
    long long value;
    bool wide;
    if (n->type != TCAST_IDENTIFIER && clikeIsInt(&n->ctype) && clikeConstValue(n, &value)) {
        return constant(value, n->ctype.base, line);
    }
    switch (n->type) {
        case TCAST_NUMBER:
            if (clikeIsPointer(&n->ctype)) return nil();
            return realNumber(n->token.float_val, n->ctype.base, line);
        case TCAST_STRING:
            return textNode(n->token.lexeme, n->token.length, TYPE_STRING, line);
        case TCAST_IDENTIFIER:
            if (isFunction(n)) return addressOf(xFunctionName(n), NULL);
            if (n->decl) return xVariable(n->decl, line);
            {
                // stdin, stdout or stderr
                char name[MAX_SYMBOL_LENGTH];
                snprintf(name, sizeof(name), "%.*s", n->token.length, n->token.lexeme);
                return typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, name, line), &n->ctype);
            }
        case TCAST_BINOP: {
            ClikeTokenType op = n->token.type;
            if (op == CLIKE_TOKEN_AND_AND || op == CLIKE_TOKEN_OR_OR) return xLogical(n);
            if (n->var_type == TYPE_BOOLEAN) return xCompare(n);
            AST *x = xOperation(n, op, &wide);
            return wide ? wrapped(x, TYPE_UINT32, line) : x;
        }
        case TCAST_UNOP: {
            if (n->token.type == CLIKE_TOKEN_BANG) return xNot(n);
            AST *x = xMinusOrNot(n, &wide);
            return wide ? wrapped(x, TYPE_UINT32, line) : x;
        }
        case TCAST_TERNARY: return xTernary(n);
        case TCAST_ASSIGN: return xAssign(n, true);
        case TCAST_ARRAY_ACCESS: {
            ASTNodeClike *base = n->left;
            if (base->ctype.dims > 0 || !clikeIsPointer(&base->ctype)) return xAccess(n, 0);
            // p[0] is *p, whatever p points at, and p[i] is *(p + i) when p isn't a variable
            bool first = clikeConstValue(n->children[0], &value) && value == 0;
            if (!first && (base->type == TCAST_IDENTIFIER || base->type == TCAST_MEMBER)) return xAccess(n, 0);
            AST *address = xExpr(base);
            if (!first) address = typed(binary(CLIKE_TOKEN_PLUS, false, address, xIndex(n->children[0]), TYPE_POINTER, line), &base->ctype);
            AST *target = mkBare(AST_DEREFERENCE);
            setLeft(target, address);
            return typed(target, &n->ctype);
        }
        case TCAST_MEMBER: return xMember(n);
        case TCAST_ADDR: return xAddress(n);
        case TCAST_DEREF: {
            AST *target = mkBare(AST_DEREFERENCE);
            setLeft(target, xPointer(n->left, &n->left->ctype));
            return typed(target, &n->ctype);
        }
        case TCAST_CAST: return xAs(n->left, &n->ctype, TO_VALUE);
        case TCAST_CALL: return xCall(n);
        case TCAST_THREAD_SPAWN: return newThreadSpawn(xExpr(n->left));
        case TCAST_THREAD_JOIN: return newThreadJoin(xExpr(n->left));
        default: return nil();
    }
}

// ---- Statements ----

static AST *xStmt(ASTNodeClike *n);

static AST *mkIf(AST *condition, AST *yes, AST *no) {
    AST *n = mkBare(AST_IF);
    setLeft(n, condition);
    setRight(n, yes ? yes : mkBare(AST_COMPOUND));
    if (no) setExtra(n, no);
    return n;
}

// An expression whose value nobody uses; NULL when it does nothing.
static AST *xEffect(ASTNodeClike *n) {
    if (!hasEffect(n) || clikeNoRoomFor(n)) return NULL;
    int line = n->token.line;
    switch (n->type) {
        case TCAST_ASSIGN: return xAssign(n, false);
        case TCAST_CALL:
        case TCAST_THREAD_SPAWN:
        case TCAST_THREAD_JOIN: return xExpr(n);
        case TCAST_CAST: return xEffect(n->left);
        case TCAST_TERNARY: return mkIf(xCond(n->left), xEffect(n->right), xEffect(n->third));
        case TCAST_BINOP:
            if (n->token.type == CLIKE_TOKEN_AND_AND) return mkIf(xCond(n->left), xEffect(n->right), NULL);
            if (n->token.type == CLIKE_TOKEN_OR_OR) return mkIf(xCond(n->left), NULL, xEffect(n->right));
            break;
        default: break;
    }
    AST *value = mk(AST_EXPR_STMT, TOKEN_IDENTIFIER, "", line);
    setLeft(value, xExpr(n));
    return value;
}

static AST *mkVarDecl(ASTNodeClike *n, bool global) {
    int line = n->token.line;
    AST *decl = mkBare(AST_VAR_DECL);
    addChild(decl, xVariable(n, line));
    setRight(decl, typeNode(&n->ctype, line));
    decl->var_type = n->var_type;
    decl->is_global_scope = global;
    return decl;
}

// char s[8] = "abc" is an array of its characters, and with `whole` of the zeros after them as well.
static AST *xInitialValue(ASTNodeClike *n, bool whole) {
    if (n->left->type != TCAST_STRING || !isArray(&n->ctype)) return xAs(n->left, &n->ctype, TO_VARIABLE);
    const ClikeToken *text = &n->left->token;
    AST *array = mkBare(AST_ARRAY_LITERAL);
    array->var_type = TYPE_ARRAY;
    for (int i = 0; i < n->ctype.dim[0] && (whole || i < text->length); i++) {
        addChild(array, charNode(i < text->length ? text->lexeme[i] : 0, text->line));
    }
    return typed(array, &n->ctype);
}

static AST *xVarDecl(ASTNodeClike *n, bool global) {
    AST *decl = mkVarDecl(n, global);
    if (n->left) setLeft(decl, xInitialValue(n, false));
    if (!isArray(&n->ctype) || n->ctype.dim[0] > 0) return decl;
    // int a[n]: an array sized now
    AST *group = mkGroup();
    addChild(group, decl);
    addChild(group, call("setlength", xVariable(n, n->token.line), xIndex(n->array_dim_exprs[0]), TYPE_VOID, n->token.line));
    return group;
}

static AST *xBlock(ASTNodeClike *n) {
    AST *block = mkBare(AST_COMPOUND);
    for (int i = 0; n && i < n->child_count; i++) {
        AST *s = xStmt(n->children[i]);
        if (s) addChild(block, s);
    }
    return block;
}

static AST *xBody(ASTNodeClike *n) {
    AST *s = n ? xStmt(n) : NULL;
    return s ? s : mkBare(AST_COMPOUND);
}

static AST *xFor(ASTNodeClike *n) {
    AST *outer = mkBare(AST_COMPOUND);
    if (n->left && n->left->type == TCAST_COMPOUND) {
        for (int i = 0; i < n->left->child_count; i++) {
            AST *s = xStmt(n->left->children[i]);
            if (s) addChild(outer, s);
        }
    } else if (n->left) {
        AST *s = xStmt(n->left);
        if (s) addChild(outer, s);
    }
    AST *loop = mkBare(AST_WHILE);
    setLeft(loop, n->right ? xCond(n->right) : truth(true, n->token.line));
    setRight(loop, xBody(n->child_count > 0 ? n->children[0] : NULL));
    AST *step = n->third ? xStmt(n->third) : NULL;
    if (step) setExtra(loop, step);
    addChild(outer, loop);
    return outer;
}

/* A switch's branches share one scope, and a jump to a later one skips the declarations before it: the
 * variables are made in front of the switch, and only their first values are set in the branch. */
static AST *xSwitch(ASTNodeClike *n) {
    AST *outer = mkBare(AST_COMPOUND);
    AST *node = mkBare(AST_CASE);
    node->i_val = AST_CASE_C_SWITCH;
    bool chars = n->left->var_type == TYPE_CHAR;
    for (int i = 0; i < n->child_count; i++) {
        if (n->children[i]->has_value && (n->children[i]->value < 0 || n->children[i]->value > 255)) chars = false;
    }
    bool text = clikeIsText(&n->left->ctype);
    ClikeType type = text ? n->left->ctype : clikeScalar(clikePromotedType(n->left->ctype.base));
    setLeft(node, chars ? xExpr(n->left) : xAs(n->left, &type, TO_VALUE));
    for (int i = 0; i < n->child_count; i++) {
        ASTNodeClike *from = n->children[i];
        AST *branch = mkBare(AST_CASE_BRANCH);
        if (from->has_value) {
            int at = from->left->token.line;
            setLeft(branch, chars ? charNode(from->value, at) : number(clikeWrapToType(from->value, type.base), type.base, at));
        } else if (from->left && text) {
            setLeft(branch, xText(from->left));
        }
        AST *body = mkGroup();
        for (int k = 0; k < from->child_count; k++) {
            ASTNodeClike *item = from->children[k];
            AST *s = NULL;
            if (item->type == TCAST_VAR_DECL) {
                addChild(outer, mkVarDecl(item, false));
                if (item->left) {
                    s = mk(AST_ASSIGN, TOKEN_ASSIGN, "=", item->token.line);
                    setLeft(s, xVariable(item, item->token.line));
                    setRight(s, xInitialValue(item, true));
                    typed(s, &item->ctype);
                }
            } else {
                s = xStmt(item);
            }
            if (s) addChild(body, s);
        }
        setRight(branch, body);
        addChild(node, branch);
    }
    addChild(outer, node);
    return outer;
}

static AST *xStmt(ASTNodeClike *n) {
    if (!n) return NULL;
    int line = n->token.line;
    if (noRoom(line)) return NULL;
    switch (n->type) {
        case TCAST_COMPOUND: return xBlock(n);
        case TCAST_VAR_DECL: return xVarDecl(n, false);
        case TCAST_EXPR_STMT: return xEffect(n->left);
        case TCAST_IF: return mkIf(xCond(n->left), xBody(n->right), n->third ? xBody(n->third) : NULL);
        case TCAST_WHILE: {
            AST *loop = mkBare(AST_WHILE);
            setLeft(loop, xCond(n->left));
            setRight(loop, xBody(n->right));
            return loop;
        }
        case TCAST_DO_WHILE: {
            AST *loop = mkBare(AST_REPEAT);
            setLeft(loop, xBody(n->right));
            AST *done = mk(AST_UNARY_OP, TOKEN_NOT, "not", line);
            AST *more = xCond(n->left);
            if (more->var_type != TYPE_BOOLEAN) {
                AST *zero = more->var_type == TYPE_CHAR ? charNode(0, line) : number(0, TYPE_INT32, line);
                more = binary(CLIKE_TOKEN_BANG_EQUAL, false, more, zero, TYPE_BOOLEAN, line);
            }
            setLeft(done, more);
            done->var_type = TYPE_BOOLEAN;
            setRight(loop, done);
            return loop;
        }
        case TCAST_FOR: return xFor(n);
        case TCAST_SWITCH: return xSwitch(n);
        case TCAST_BREAK: return mk(AST_BREAK, TOKEN_BREAK, "break", line);
        case TCAST_CONTINUE: return mk(AST_CONTINUE, TOKEN_CONTINUE, "continue", line);
        case TCAST_RETURN: {
            AST *result = mk(AST_RETURN, TOKEN_RETURN, "return", line);
            if (n->left) setLeft(result, xAs(n->left, &currentFunction->ctype, TO_CALL));
            return result;
        }
        default: return xEffect(n);
    }
}

// ---- Declarations ----

// Whether control can't come out at the end of a statement. A loop counts as one it can leave.
static bool neverEnds(const ASTNodeClike *n) {
    if (!n || clikeNoRoomFor(n)) return false;
    if (n->type == TCAST_RETURN) return true;
    if (n->type == TCAST_COMPOUND) return n->child_count > 0 && neverEnds(n->children[n->child_count - 1]);
    return n->type == TCAST_IF && neverEnds(n->right) && neverEnds(n->third);
}

// What a function returns that ends without a return: main's 0, and for the others, where C leaves it
// open, nothing of the right type. A struct has no such value.
static AST *emptyResult(const ClikeType *t, int line) {
    AST *value;
    if (clikeIsPointer(t)) value = nil();
    else if (clikeIsText(t)) value = textNode("", 0, TYPE_STRING, line);
    else if (clikeIsReal(t)) value = realNumber(0.0, t->base, line);
    else if (clikeIsInt(t)) value = constant(0, t->base, line);
    else return NULL;
    AST *result = mk(AST_RETURN, TOKEN_RETURN, "return", line);
    setLeft(result, value);
    return result;
}

/* A parameter's cell takes the type of the value it is given, and the VM gives a small whole number the
 * type int. A long, byte or unsigned parameter that is assigned to is copied into a variable, which has
 * its own type. So is one of a function whose address is used: a call through it converts nothing.
 * (An int parameter always gets an int: see asArgument.) */
static bool needsVariable(const ASTNodeClike *f, const ASTNodeClike *param) {
    return clikeIsInt(&param->ctype) && param->ctype.base != TYPE_INT32 && (f->changed || param->changed);
}

static void copyParameter(ASTNodeClike *param, AST *parameter, AST *body) {
    char name[MAX_SYMBOL_LENGTH], value[MAX_SYMBOL_LENGTH + 8];
    vmName(param, name, sizeof(name));
    snprintf(value, sizeof(value), "%s__arg", name);
    freeAST(parameter->children[0]);
    parameter->child_count = 0;
    addChild(parameter, typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, value, param->token.line), &param->ctype));
    AST *variable = mkVarDecl(param, false);
    setLeft(variable, typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, value, param->token.line), &param->ctype));
    addChild(body, variable);
}

static AST *xFunction(ASTNodeClike *f) {
    char name[MAX_SYMBOL_LENGTH];
    int line = f->token.line;
    bool is_void = f->var_type == TYPE_VOID;
    vmName(f, name, sizeof(name));
    AST *fn = mk(is_void ? AST_PROCEDURE_DECL : AST_FUNCTION_DECL, TOKEN_IDENTIFIER, name, line);
    fn->var_type = f->var_type;
    AST *body = mkBare(AST_COMPOUND);
    for (int i = 0; i < f->left->child_count; i++) {
        AST *parameter = mkVarDecl(f->left->children[i], false);
        addChild(fn, parameter);
        if (needsVariable(f, f->left->children[i])) copyParameter(f->left->children[i], parameter, body);
    }
    currentFunction = f;
    AST *statements = xBlock(f->right);
    currentFunction = NULL;
    if (body->child_count > 0) {
        addChild(body, statements);
    } else {
        freeAST(body);
        body = statements;
    }
    if (is_void) {
        setRight(fn, body);
    } else {
        AST *last = neverEnds(f->right) ? NULL : emptyResult(&f->ctype, line);
        if (last) addChild(body, last);
        setRight(fn, typeNode(&f->ctype, line));
        setExtra(fn, body);
    }
    return fn;
}

static AST *recordType(const ASTNodeClike *decl) {
    AST *record = mkBare(AST_RECORD_TYPE);
    record->var_type = TYPE_RECORD;
    for (int i = 0; i < decl->child_count; i++) addChild(record, mkVarDecl(decl->children[i], false));
    return record;
}

void clikeRegisterStructTypes(void) {
    for (ClikeStruct *s = clikeStructList(); s; s = s->next) {
        if (!s->decl || s->record) continue;
        char name[MAX_SYMBOL_LENGTH];
        recordName(s, name, sizeof(name));
        AST *record = recordType(s->decl);
        insertType(name, record); // Keeps a copy
        freeAST(record);
        s->record = lookupType(name);
    }
}

static void addStructs(ASTNodeClike *tree, AST *decls) {
    for (int i = 0; i < tree->child_count; i++) {
        const ASTNodeClike *d = tree->children[i];
        if (d->type != TCAST_STRUCT_DECL || !d->ctype.record) continue;
        char name[MAX_SYMBOL_LENGTH];
        recordName(d->ctype.record, name, sizeof(name));
        AST *type = mk(AST_TYPE_DECL, TOKEN_IDENTIFIER, name, d->token.line);
        setLeft(type, d->ctype.record->record);
        type->var_type = TYPE_RECORD;
        addChild(decls, type);
    }
}

static void addVariables(ASTNodeClike *tree, AST *decls) {
    for (int i = 0; i < tree->child_count; i++) {
        if (tree->children[i]->type == TCAST_VAR_DECL) addChild(decls, xVarDecl(tree->children[i], true));
    }
}

static void addFunctions(ASTNodeClike *tree, AST *decls) {
    for (int i = 0; i < tree->child_count; i++) {
        ASTNodeClike *d = tree->children[i];
        if (d->type == TCAST_FUN_DECL && d->right) addChild(decls, xFunction(d));
    }
}

/* C functions are file-scope: any function may call one defined further down
 * the file, or in a module imported after it. The shared compiler resolves a
 * call through the procedure table, which Pascal's parser and Rea's semantic
 * pass fill before compiling. Declare every routine up front, the way Pascal's
 * addProcedure does; compiling each body then defines it. */
static void declareRoutinesAhead(AST *decls) {
    if (!procedure_table) return;
    for (int i = 0; i < decls->child_count; i++) {
        AST *d = decls->children[i];
        if (d->type != AST_FUNCTION_DECL && d->type != AST_PROCEDURE_DECL) continue;
        char lower[MAX_SYMBOL_LENGTH];
        snprintf(lower, sizeof(lower), "%s", d->token->value);
        toLowerString(lower);
        if (hashTableLookup(procedure_table, lower)) continue;
        Symbol *sym = (Symbol *)calloc(1, sizeof(Symbol));
        if (!sym) continue;
        sym->name = strdup(lower);
        sym->type_def = copyAST(d);
        if (!sym->name || !sym->type_def) {
            free(sym->name);
            if (sym->type_def) freeAST(sym->type_def);
            free(sym);
            continue;
        }
        sym->type = d->var_type;
        sym->arity = (uint8_t)d->child_count;
        sym->is_defined = false;
        hashTableInsert(procedure_table, sym);
    }
}

// ---- The program ----

const ASTNodeClike *clikeFindMain(ASTNodeClike *program) {
    for (int m = clikeModuleCount(); m >= 0; m--) {
        const ASTNodeClike *tree = m == clikeModuleCount() ? program : clikeModuleTree(m);
        for (int i = 0; i < tree->child_count; i++) {
            const ASTNodeClike *d = tree->children[i];
            if (d->type == TCAST_FUN_DECL && d->right && d->token.length == 4 && strncasecmp(d->token.lexeme, "main", 4) == 0) return d;
        }
    }
    return NULL;
}

// The program calls main, and what main returns is the program's exit status. A module has no main.
static void addMainCall(ASTNodeClike *program, AST *decls, AST *stmts) {
    const ASTNodeClike *entry = clikeFindMain(program);
    if (!entry) return;
    AST *run = mk(AST_PROCEDURE_CALL, TOKEN_IDENTIFIER, "main", 0);
    if (!clikeIsInt(&entry->ctype)) {
        addChild(stmts, run);
        return;
    }
    static const char kStatus[] = "main__status";
    ClikeType type = clikeScalar(TYPE_INT32);
    run->var_type = entry->var_type;
    AST *decl = mkBare(AST_VAR_DECL);
    addChild(decl, typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, kStatus, 0), &type));
    setRight(decl, typeNode(&type, 0));
    decl->var_type = TYPE_INT32;
    decl->is_global_scope = true;
    addChild(decls, decl);

    AST *keep = mk(AST_ASSIGN, TOKEN_ASSIGN, "=", 0);
    setLeft(keep, typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, kStatus, 0), &type));
    setRight(keep, run);
    addChild(stmts, typed(keep, &type));
    AST *failed = binary(CLIKE_TOKEN_BANG_EQUAL, false, typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, kStatus, 0), &type),
                         number(0, TYPE_INT32, 0), TYPE_BOOLEAN, 0);
    AST *halt = call("halt", typed(mk(AST_VARIABLE, TOKEN_IDENTIFIER, kStatus, 0), &type), NULL, TYPE_VOID, 0);
    addChild(stmts, mkIf(failed, halt, NULL));
}

AST *translateClikeToShared(ASTNodeClike *program) {
    if (!program) return NULL;
    clikeRegisterStructTypes();

    AST *root = mk(AST_PROGRAM, TOKEN_IDENTIFIER, "program", 0);
    AST *block = mkBare(AST_BLOCK);
    AST *decls = mkBare(AST_COMPOUND);
    AST *stmts = mkBare(AST_COMPOUND);
    setRight(root, block);
    addChild(block, decls);
    addChild(block, stmts);

    // What the imports declare comes first, and globals get their first values in that order too
    int errors = clike_error_count;
    int count = clikeModuleCount();
    for (int i = 0; i <= count; i++) addStructs(i < count ? clikeModuleTree(i) : program, decls);
    for (int i = 0; i <= count; i++) addVariables(i < count ? clikeModuleTree(i) : program, decls);
    for (int i = 0; i <= count; i++) addFunctions(i < count ? clikeModuleTree(i) : program, decls);
    if (clike_error_count > errors) {
        freeAST(root);
        return NULL;
    }
    declareRoutinesAhead(decls);
    addMainCall(program, decls, stmts);
    return root;
}
