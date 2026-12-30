#include "clike/parser.h"
#include "core/utils.h"
#include "clike/errors.h"
#include "common/stack_guard.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VarType clikeTokenTypeToVarType(ClikeTokenType t) {
    switch (t) {
        case CLIKE_TOKEN_INT:        return TYPE_INT32;
        case CLIKE_TOKEN_LONG:       return TYPE_INT64;
        case CLIKE_TOKEN_LONG_LONG:  return TYPE_INT64;
        case CLIKE_TOKEN_FLOAT:      return TYPE_FLOAT;
        case CLIKE_TOKEN_DOUBLE:     return TYPE_DOUBLE;
        case CLIKE_TOKEN_LONG_DOUBLE:return TYPE_LONG_DOUBLE;
        case CLIKE_TOKEN_STR:        return TYPE_UNICODE_STRING;
        case CLIKE_TOKEN_TEXT:       return TYPE_FILE;
        case CLIKE_TOKEN_MSTREAM:    return TYPE_MEMORYSTREAM;
        case CLIKE_TOKEN_TASK:       return TYPE_TASK;
        case CLIKE_TOKEN_CHANNEL:    return TYPE_CHANNEL;
        case CLIKE_TOKEN_VOID:       return TYPE_VOID;
        case CLIKE_TOKEN_CHAR:       return TYPE_CHAR;
        case CLIKE_TOKEN_BYTE:       return TYPE_BYTE;
        case CLIKE_TOKEN_WORD:       return TYPE_WORD;
        case CLIKE_TOKEN_UINT8:      return TYPE_UINT8;
        case CLIKE_TOKEN_UINT16:     return TYPE_UINT16;
        case CLIKE_TOKEN_UINT32:     return TYPE_UINT32;
        case CLIKE_TOKEN_UINT64:     return TYPE_UINT64;
        default:                     return TYPE_UNKNOWN;
    }
}

// ---- Structs ----

static PSCAL_THREAD_LOCAL ClikeStruct *clike_structs = NULL;

ClikeStruct *clikeStructByName(const char *name, int length, bool create) {
    for (ClikeStruct *s = clike_structs; s; s = s->next) {
        if (strncmp(s->name, name, (size_t)length) == 0 && s->name[length] == '\0') return s;
    }
    if (!create) return NULL;
    ClikeStruct *made = (ClikeStruct*)calloc(1, sizeof(ClikeStruct));
    if (made) made->name = strndup(name, (size_t)length);
    if (!made || !made->name) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
    made->next = clike_structs;
    clike_structs = made;
    return made;
}

ClikeStruct *clikeStructList(void) {
    return clike_structs;
}

struct AST *clikeLookupStruct(const char *name) {
    ClikeStruct *found = name ? clikeStructByName(name, (int)strlen(name), false) : NULL;
    return found ? found->record : NULL;
}

void clikeFreeStructs(void) {
    while (clike_structs) {
        ClikeStruct *next = clike_structs->next;
        free(clike_structs->name);
        free(clike_structs);
        clike_structs = next;
    }
}

// ---- Tokens and errors ----

static void advanceParser(ParserClike *p) {
    const ClikeToken *passed = &p->current;
    bool runs_on = passed->type == CLIKE_TOKEN_STRING && passed->length > 0 && memchr(passed->lexeme, '\n', (size_t)passed->length);
    p->long_string = runs_on ? passed->line : 0;
    p->current = p->next;
    if (!p->failed) p->next = clikeNextToken(&p->lexer);
}

// Prints the first syntax error and ends the parse: from here on there is only the end of the file,
// which every loop below stops at. What follows a syntax error would mostly be about the error.
static void syntaxErrorAt(ParserClike *p, ClikeToken at, const char *format, ...) {
    if (p->failed) return;
    p->failed = true;
    clike_error_count++;
    if (p->current.type == CLIKE_TOKEN_UNKNOWN && p->current.error) {
        fprintf(stderr, "Parse error at %s: %s", pscalPlaceName(p->current.line, p->current.column), p->current.error);
        if (strncmp(p->current.error, "unexpected character", 20) == 0) {
            fprintf(stderr, " '%.*s'", p->current.length, p->current.lexeme);
        }
    } else {
        fprintf(stderr, "Parse error at %s: ", pscalPlaceName(at.line, at.column));
        va_list args;
        va_start(args, format);
        vfprintf(stderr, format, args);
        va_end(args);
    }
    if (p->long_string) fprintf(stderr, " (the string that starts on line %d runs on over the line end)",
                                 pscalPlainLine(p->long_string));
    fputc('\n', stderr);
    p->current.type = CLIKE_TOKEN_EOF;
    p->current.length = 0;
    p->current.error = NULL;
    p->next = p->current;
}

// Asked by the functions that a program's nesting goes through.
static void refuseDeepNesting(ParserClike *p) {
    if (pscalStackLow()) syntaxErrorAt(p, p->current, PSCAL_NESTED_TOO_DEEPLY);
}

// What the current token is, for a message.
static const char *foundText(const ParserClike *p, char *buffer, size_t size) {
    if (p->current.type == CLIKE_TOKEN_EOF) snprintf(buffer, size, "the end of the file");
    else if (p->current.type == CLIKE_TOKEN_STRING) snprintf(buffer, size, "a string");
    else if (p->current.type == CLIKE_TOKEN_CHAR_LITERAL) snprintf(buffer, size, "'%.*s'", p->current.length, p->current.lexeme);
    else snprintf(buffer, size, "'%.*s'", p->current.length, p->current.lexeme);
    return buffer;
}

static bool check(const ParserClike *p, ClikeTokenType type) {
    return p->current.type == type;
}

static bool matchToken(ParserClike *p, ClikeTokenType type) {
    if (p->current.type != type) return false;
    advanceParser(p);
    return true;
}

static void expected(ParserClike *p, const char *what) {
    char found[128];
    syntaxErrorAt(p, p->current, "expected %s, found %s", what, foundText(p, found, sizeof(found)));
}

static void expectToken(ParserClike *p, ClikeTokenType type) {
    if (matchToken(p, type)) return;
    if (check(p, CLIKE_TOKEN_COMMA) && (type == CLIKE_TOKEN_SEMICOLON || type == CLIKE_TOKEN_RPAREN)) {
        syntaxErrorAt(p, p->current, "the comma operator is not supported; use separate statements");
        return;
    }
    char what[16];
    snprintf(what, sizeof(what), "'%s'", clikeTokenTypeToString(type));
    expected(p, what);
}

static ClikeToken expectName(ParserClike *p, const char *what) {
    ClikeToken name = p->current;
    if (!matchToken(p, CLIKE_TOKEN_IDENTIFIER)) expected(p, what);
    return name;
}

static bool tokenIs(const ClikeToken *t, const char *word) {
    return (int)strlen(word) == t->length && strncmp(t->lexeme, word, (size_t)t->length) == 0;
}

// ---- Types ----

static bool isTypeWord(ClikeTokenType t) {
    return clikeTokenTypeToVarType(t) != TYPE_UNKNOWN || t == CLIKE_TOKEN_STRUCT;
}

static bool startsType(ClikeTokenType t) {
    return isTypeWord(t) || t == CLIKE_TOKEN_CONST;
}

// C's words that CLike has no use for, and what to write instead. They are ordinary names to the lexer,
// so a program may have a variable called `inline`; only what follows shows which one is meant.
static const char *missingWordHint(const ClikeToken *t) {
    static const struct { const char *word; const char *hint; } kWords[] = {
        {"unsigned", "'unsigned' is not supported; the unsigned types are uint8, uint16, uint32 and uint64"},
        {"signed", "'signed' is not supported"},
        {"short", "'short' is not supported; use int"},
        {"static", "'static' is not supported; use a global variable"},
        {"extern", "'extern' is not supported; use import"},
        {"typedef", "'typedef' is not supported; use the type's own name"},
        {"union", "'union' is not supported; use a struct"},
        {"goto", "'goto' is not supported; use a loop with break and continue"},
        {"register", "'register' is not supported; leave it out"},
        {"volatile", "'volatile' is not supported; leave it out"},
        {"inline", "'inline' is not supported; leave it out"},
        {"restrict", "'restrict' is not supported; leave it out"},
        {"auto", "'auto' is not supported; use the variable's type"},
        {"bool", "there is no type 'bool'; use int"},
        {"_Bool", "there is no type '_Bool'; use int"},
        {"size_t", "there is no type 'size_t'; use long"},
        {"FILE", "there is no type 'FILE'; a file is a variable of type text"},
    };
    for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); i++) {
        if (tokenIs(t, kWords[i].word)) return kWords[i].hint;
    }
    return NULL;
}

// A name where a declaration would have its type: `Foo x`, `unsigned int x`, `static int x`,
// `Foo *x = ...`. Reports it and returns true.
static bool refuseUnknownType(ParserClike *p) {
    if (check(p, CLIKE_TOKEN_ENUM)) {
        syntaxErrorAt(p, p->current, "'enum' is not supported; use const int variables");
        return true;
    }
    if (!check(p, CLIKE_TOKEN_IDENTIFIER)) return false;
    ClikeTokenType after = p->next.type;
    bool declares = after == CLIKE_TOKEN_IDENTIFIER || startsType(after) || after == CLIKE_TOKEN_ENUM ||
                    (after == CLIKE_TOKEN_LBRACE && missingWordHint(&p->current));
    if (!declares && after == CLIKE_TOKEN_STAR) {
        ClikeLexer ahead = p->lexer; // It is just past the '*'
        ClikeToken name = clikeNextToken(&ahead);
        ClikeToken then = clikeNextToken(&ahead);
        declares = name.type == CLIKE_TOKEN_IDENTIFIER &&
                   (then.type == CLIKE_TOKEN_EQUAL || then.type == CLIKE_TOKEN_SEMICOLON ||
                    then.type == CLIKE_TOKEN_COMMA);
    }
    if (!declares) return false;
    const char *hint = missingWordHint(&p->current);
    if (hint) syntaxErrorAt(p, p->current, "%s", hint);
    else syntaxErrorAt(p, p->current, "unknown type '%.*s'", p->current.length, p->current.lexeme);
    return true;
}

typedef struct {
    ClikeType type;
    ClikeToken token;    // As written, for the tree dump
    bool is_const;
    bool defines_struct;
} BaseType;

static void structBody(ParserClike *p, ClikeStruct *record, ClikeToken name);

static BaseType baseType(ParserClike *p) {
    refuseDeepNesting(p);
    BaseType base;
    memset(&base, 0, sizeof(base));
    base.type = clikeScalar(TYPE_INT32);
    while (matchToken(p, CLIKE_TOKEN_CONST)) base.is_const = true;
    base.token = p->current;
    ClikeTokenType word = p->current.type;
    if (word == CLIKE_TOKEN_STRUCT) {
        advanceParser(p);
        if (check(p, CLIKE_TOKEN_LBRACE)) {
            syntaxErrorAt(p, p->current, "a struct needs a name");
            return base;
        }
        ClikeToken name = expectName(p, "a struct name");
        base.token = name;
        base.type = clikeScalar(TYPE_RECORD);
        base.type.record = clikeStructByName(name.lexeme, name.length, true);
        if (check(p, CLIKE_TOKEN_LBRACE)) {
            base.defines_struct = true;
            structBody(p, base.type.record, name);
        }
    } else if (isTypeWord(word)) {
        advanceParser(p);
        base.type = clikeScalar(clikeTokenTypeToVarType(word));
        if (word == CLIKE_TOKEN_LONG) {
            if (matchToken(p, CLIKE_TOKEN_DOUBLE)) {
                base.type.base = TYPE_LONG_DOUBLE;
                base.token.type = CLIKE_TOKEN_LONG_DOUBLE;
            } else {
                if (matchToken(p, CLIKE_TOKEN_LONG)) base.token.type = CLIKE_TOKEN_LONG_LONG;
                matchToken(p, CLIKE_TOKEN_INT);
            }
        }
    } else if (!refuseUnknownType(p)) {
        expected(p, "a type");
    }
    while (matchToken(p, CLIKE_TOKEN_CONST)) base.is_const = true;
    return base;
}

static bool pointerStars(ParserClike *p, ClikeType *type, bool *is_const) {
    if (!matchToken(p, CLIKE_TOKEN_STAR)) return false;
    type->pointer = true;
    type->const_target = *is_const;
    *is_const = false;
    while (matchToken(p, CLIKE_TOKEN_CONST)) *is_const = true;
    if (check(p, CLIKE_TOKEN_STAR)) syntaxErrorAt(p, p->current, "a pointer to a pointer is not supported");
    return true;
}

static ASTNodeClike* expression(ParserClike *p);
static ASTNodeClike* conditional(ParserClike *p);
static ASTNodeClike* unary(ParserClike *p);

static ASTNodeClike *typeNameNode(const BaseType *base) {
    ASTNodeClike *node = newASTNodeClike(TCAST_IDENTIFIER, base->token);
    clikeSetType(node, clikeScalar(base->type.base));
    return node;
}

// `*name[size]...`: one variable, field or parameter of the declaration that `base` starts.
static ASTNodeClike *declarator(ParserClike *p, const BaseType *base, ASTNodeTypeClike kind) {
    ClikeType type = base->type;
    bool is_const = base->is_const;
    pointerStars(p, &type, &is_const);
    if (check(p, CLIKE_TOKEN_LPAREN)) {
        syntaxErrorAt(p, p->current,
                      "function pointer declarations are not supported; an int holds a function's address (int f; f = &name;)");
    }
    ClikeToken name = p->current;
    if (kind == TCAST_PARAM && !check(p, CLIKE_TOKEN_IDENTIFIER)) {
        name.lexeme = "";
        name.length = 0;
        name.type = CLIKE_TOKEN_IDENTIFIER;
    } else {
        name = expectName(p, "a name");
    }
    ASTNodeClike *node = newASTNodeClike(kind, name);
    node->is_const = is_const;
    while (matchToken(p, CLIKE_TOKEN_LBRACKET)) {
        if (type.dims == CLIKE_MAX_DIMS) {
            syntaxErrorAt(p, p->current, "an array has at most %d dimensions", CLIKE_MAX_DIMS);
            break;
        }
        ASTNodeClike **grown = (ASTNodeClike**)realloc(node->array_dim_exprs,
                                                       sizeof(ASTNodeClike*) * (size_t)(type.dims + 1));
        if (!grown) break;
        node->array_dim_exprs = grown;
        ASTNodeClike *size = check(p, CLIKE_TOKEN_RBRACKET) ? NULL : conditional(p);
        grown[type.dims++] = size;
        node->dim_count = type.dims;
        if (size) size->parent = node;
        expectToken(p, CLIKE_TOKEN_RBRACKET);
    }
    clikeSetType(node, type);
    if (kind == TCAST_PARAM) setLeftClike(node, typeNameNode(base));
    else setRightClike(node, typeNameNode(base));
    return node;
}

static void refuseInitialiserList(ParserClike *p) {
    if (check(p, CLIKE_TOKEN_LBRACE)) {
        syntaxErrorAt(p, p->current, "initialiser lists {...} are not supported; assign the elements one by one");
    }
}

static void initialiser(ParserClike *p, ASTNodeClike *decl) {
    if (!matchToken(p, CLIKE_TOKEN_EQUAL)) return;
    refuseInitialiserList(p);
    setLeftClike(decl, expression(p));
}

static void structBody(ParserClike *p, ClikeStruct *record, ClikeToken name) {
    if (record->decl) {
        syntaxErrorAt(p, name, "redefinition of struct '%s'", record->name);
        return;
    }
    ASTNodeClike *node = newASTNodeClike(TCAST_STRUCT_DECL, name);
    clikeSetType(node, clikeScalar(TYPE_RECORD));
    node->ctype.record = record;
    record->decl = node;
    expectToken(p, CLIKE_TOKEN_LBRACE);
    while (!check(p, CLIKE_TOKEN_RBRACE) && !check(p, CLIKE_TOKEN_EOF)) {
        BaseType base = baseType(p);
        if (base.defines_struct && matchToken(p, CLIKE_TOKEN_SEMICOLON)) continue;
        do {
            addChildClike(node, declarator(p, &base, TCAST_VAR_DECL));
        } while (matchToken(p, CLIKE_TOKEN_COMMA));
        if (check(p, CLIKE_TOKEN_EQUAL)) syntaxErrorAt(p, p->current, "a struct field cannot have an initial value");
        expectToken(p, CLIKE_TOKEN_SEMICOLON);
    }
    expectToken(p, CLIKE_TOKEN_RBRACE);
    addChildClike(p->program, node);
}

// ---- Expressions ----

static ASTNodeClike *numberNode(ClikeToken token) {
    ASTNodeClike *node = newASTNodeClike(TCAST_NUMBER, token);
    clikeSetType(node, clikeScalar(token.type == CLIKE_TOKEN_CHAR_LITERAL ? TYPE_CHAR : token.number_type));
    return node;
}

static ASTNodeClike *errorNode(ParserClike *p) {
    ClikeToken token = p->current;
    token.number_type = TYPE_INT32;
    return numberNode(token);
}

// One string of all the adjacent string literals, their escapes turned into characters.
static ASTNodeClike *stringNode(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_STRING, p->current);
    size_t used = 0;
    if (!check(p, CLIKE_TOKEN_STRING)) {
        expected(p, "a string");
        return node;
    }
    while (check(p, CLIKE_TOKEN_STRING)) {
        const char *from = p->current.lexeme;
        int length = p->current.length;
        // No escape stands for more bytes than it is written with.
        char *grown = (char*)realloc(node->text, used + (size_t)length + 1);
        if (!grown) break;
        node->text = grown;
        for (int i = 0; i < length;) {
            if (from[i] != '\\') {
                grown[used++] = from[i++];
                continue;
            }
            char bytes[4];
            int taken = 1;
            int count = clikeReadEscape(from + i, length - i, bytes, &taken);
            for (int k = 0; k < count; k++) grown[used++] = bytes[k];
            i += taken;
        }
        grown[used] = '\0';
        advanceParser(p);
    }
    node->token.lexeme = node->text ? node->text : "";
    node->token.length = (int)used;
    clikeSetType(node, clikeScalar(TYPE_UNICODE_STRING));
    return node;
}

static ASTNodeClike *postfix(ParserClike *p, ASTNodeClike *node);

static ASTNodeClike *callNode(ParserClike *p, ClikeToken name) {
    ASTNodeClike *node = newASTNodeClike(TCAST_CALL, name);
    expectToken(p, CLIKE_TOKEN_LPAREN);
    if (!check(p, CLIKE_TOKEN_RPAREN)) {
        do {
            addChildClike(node, expression(p));
        } while (matchToken(p, CLIKE_TOKEN_COMMA));
    }
    expectToken(p, CLIKE_TOKEN_RPAREN);
    return node;
}

static ASTNodeClike *spawnNode(ParserClike *p) {
    ClikeToken spawn = p->current;
    expectToken(p, CLIKE_TOKEN_SPAWN);
    ClikeToken name = expectName(p, "a function name after 'spawn'");
    ASTNodeClike *node = newThreadSpawnClike(callNode(p, name));
    node->token = spawn;
    return node;
}

// One of C's words after a '(': (unsigned long)x, (size_t)x, (FILE*)p, sizeof(unsigned int)
static bool refuseTypeInParens(ParserClike *p) {
    const char *hint = check(p, CLIKE_TOKEN_IDENTIFIER) ? missingWordHint(&p->current) : NULL;
    if (!hint) return false;
    ClikeTokenType after = p->next.type;
    bool is_type = after == CLIKE_TOKEN_IDENTIFIER || startsType(after);
    if (after == CLIKE_TOKEN_STAR || after == CLIKE_TOKEN_RPAREN) {
        ClikeLexer ahead = p->lexer; // It is just past that token
        ClikeTokenType then = clikeNextToken(&ahead).type;
        if (after == CLIKE_TOKEN_STAR) is_type = then == CLIKE_TOKEN_RPAREN;
        else is_type = then == CLIKE_TOKEN_IDENTIFIER || then == CLIKE_TOKEN_NUMBER || then == CLIKE_TOKEN_FLOAT_LITERAL ||
                       then == CLIKE_TOKEN_CHAR_LITERAL || then == CLIKE_TOKEN_LPAREN;
    }
    if (is_type) syntaxErrorAt(p, p->current, "%s", hint);
    return is_type;
}

static ASTNodeClike *primary(ParserClike *p) {
    ClikeToken token = p->current;
    switch (token.type) {
        case CLIKE_TOKEN_SPAWN:
            return spawnNode(p);
        case CLIKE_TOKEN_LPAREN: {
            advanceParser(p);
            if (refuseTypeInParens(p)) return errorNode(p);
            ASTNodeClike *inner = expression(p);
            expectToken(p, CLIKE_TOKEN_RPAREN);
            return postfix(p, inner);
        }
        case CLIKE_TOKEN_NUMBER:
        case CLIKE_TOKEN_FLOAT_LITERAL:
        case CLIKE_TOKEN_CHAR_LITERAL:
            advanceParser(p);
            return numberNode(token);
        case CLIKE_TOKEN_STRING:
            return postfix(p, stringNode(p));
        case CLIKE_TOKEN_IDENTIFIER:
            advanceParser(p);
            if (check(p, CLIKE_TOKEN_LPAREN)) return postfix(p, callNode(p, token));
            return postfix(p, newASTNodeClike(TCAST_IDENTIFIER, token));
        case CLIKE_TOKEN_LBRACE:
            refuseInitialiserList(p);
            return errorNode(p);
        default:
            expected(p, "an expression");
            return errorNode(p);
    }
}

// ++ and -- as the assignment they are: `x += 1`, whose value for the postfix form is the old x.
static ASTNodeClike *stepNode(ClikeToken op, ASTNodeClike *target, bool value_before) {
    ClikeToken one = op;
    one.type = CLIKE_TOKEN_NUMBER;
    one.lexeme = "1";
    one.length = 1;
    one.int_val = 1;
    one.number_type = TYPE_INT32;
    ASTNodeClike *node = newASTNodeClike(TCAST_ASSIGN, op);
    setLeftClike(node, target);
    setRightClike(node, numberNode(one));
    node->value_before = value_before;
    return node;
}

static ASTNodeClike *postfix(ParserClike *p, ASTNodeClike *node) {
    while (1) {
        ClikeToken op = p->current;
        if (op.type == CLIKE_TOKEN_LBRACKET) {
            // Consecutive brackets are one access: a[i][j]
            ASTNodeClike *access = newASTNodeClike(TCAST_ARRAY_ACCESS, op);
            setLeftClike(access, node);
            while (matchToken(p, CLIKE_TOKEN_LBRACKET)) {
                addChildClike(access, expression(p));
                expectToken(p, CLIKE_TOKEN_RBRACKET);
            }
            node = access;
        } else if (op.type == CLIKE_TOKEN_DOT || op.type == CLIKE_TOKEN_ARROW) {
            advanceParser(p);
            ASTNodeClike *member = newASTNodeClike(TCAST_MEMBER, op);
            setLeftClike(member, node);
            setRightClike(member, newASTNodeClike(TCAST_IDENTIFIER, expectName(p, "a field name")));
            node = member;
        } else if (op.type == CLIKE_TOKEN_PLUS_PLUS || op.type == CLIKE_TOKEN_MINUS_MINUS) {
            advanceParser(p);
            node = stepNode(op, node, true);
        } else if (op.type == CLIKE_TOKEN_LPAREN) {
            syntaxErrorAt(p, op, "only a function's name can be called");
        } else {
            return node;
        }
    }
}

// A type in parentheses, for a cast or sizeof; the node has no operand yet.
static ASTNodeClike *typeInParens(ParserClike *p) {
    ClikeToken open = p->current;
    expectToken(p, CLIKE_TOKEN_LPAREN);
    BaseType base = baseType(p);
    bool is_const = base.is_const;
    pointerStars(p, &base.type, &is_const);
    ASTNodeClike *node = newASTNodeClike(TCAST_CAST, open);
    clikeSetType(node, base.type);
    if (check(p, CLIKE_TOKEN_LBRACKET) || check(p, CLIKE_TOKEN_LPAREN)) {
        syntaxErrorAt(p, p->current, "only simple types and pointers to them can stand here");
    }
    expectToken(p, CLIKE_TOKEN_RPAREN);
    return node;
}

static ASTNodeClike *unary(ParserClike *p) {
    refuseDeepNesting(p);
    ClikeToken op = p->current;
    ASTNodeTypeClike kind;
    switch (op.type) {
        case CLIKE_TOKEN_MINUS:
        case CLIKE_TOKEN_PLUS:
        case CLIKE_TOKEN_BANG:
        case CLIKE_TOKEN_TILDE:
            kind = TCAST_UNOP;
            break;
        case CLIKE_TOKEN_BIT_AND:
            kind = TCAST_ADDR;
            break;
        case CLIKE_TOKEN_STAR:
            kind = TCAST_DEREF;
            break;
        case CLIKE_TOKEN_PLUS_PLUS:
        case CLIKE_TOKEN_MINUS_MINUS:
            advanceParser(p);
            return stepNode(op, unary(p), false);
        case CLIKE_TOKEN_SIZEOF: {
            advanceParser(p);
            ASTNodeClike *node = newASTNodeClike(TCAST_SIZEOF, op);
            bool type = check(p, CLIKE_TOKEN_LPAREN) && startsType(p->next.type);
            setLeftClike(node, type ? typeInParens(p) : unary(p));
            return node;
        }
        case CLIKE_TOKEN_LPAREN:
            if (startsType(p->next.type)) {
                ASTNodeClike *cast = typeInParens(p);
                refuseInitialiserList(p);
                setLeftClike(cast, unary(p));
                return cast;
            }
            return primary(p);
        default:
            return primary(p);
    }
    advanceParser(p);
    ASTNodeClike *node = newASTNodeClike(kind, op);
    setLeftClike(node, unary(p));
    return node;
}

static int precedenceOf(ClikeTokenType op) {
    switch (op) {
        case CLIKE_TOKEN_OR_OR: return 1;
        case CLIKE_TOKEN_AND_AND: return 2;
        case CLIKE_TOKEN_BIT_OR: return 3;
        case CLIKE_TOKEN_BIT_XOR: return 4;
        case CLIKE_TOKEN_BIT_AND: return 5;
        case CLIKE_TOKEN_EQUAL_EQUAL:
        case CLIKE_TOKEN_BANG_EQUAL: return 6;
        case CLIKE_TOKEN_LESS:
        case CLIKE_TOKEN_LESS_EQUAL:
        case CLIKE_TOKEN_GREATER:
        case CLIKE_TOKEN_GREATER_EQUAL: return 7;
        case CLIKE_TOKEN_SHL:
        case CLIKE_TOKEN_SHR: return 8;
        case CLIKE_TOKEN_PLUS:
        case CLIKE_TOKEN_MINUS: return 9;
        case CLIKE_TOKEN_STAR:
        case CLIKE_TOKEN_SLASH:
        case CLIKE_TOKEN_PERCENT: return 10;
        default: return 0;
    }
}

static ASTNodeClike *binary(ParserClike *p, int least) {
    ASTNodeClike *left = unary(p);
    for (int precedence; (precedence = precedenceOf(p->current.type)) >= least && precedence > 0;) {
        ASTNodeClike *node = newASTNodeClike(TCAST_BINOP, p->current);
        advanceParser(p);
        setLeftClike(node, left);
        setRightClike(node, binary(p, precedence + 1));
        left = node;
    }
    return left;
}

static ASTNodeClike *conditional(ParserClike *p) {
    refuseDeepNesting(p);
    ASTNodeClike *condition = binary(p, 1);
    if (!check(p, CLIKE_TOKEN_QUESTION)) return condition;
    ASTNodeClike *node = newASTNodeClike(TCAST_TERNARY, p->current);
    advanceParser(p);
    setLeftClike(node, condition);
    setRightClike(node, expression(p));
    expectToken(p, CLIKE_TOKEN_COLON);
    setThirdClike(node, conditional(p));
    return node;
}

static bool isAssignment(ClikeTokenType op) {
    switch (op) {
        case CLIKE_TOKEN_EQUAL:
        case CLIKE_TOKEN_PLUS_EQUAL:
        case CLIKE_TOKEN_MINUS_EQUAL:
        case CLIKE_TOKEN_STAR_EQUAL:
        case CLIKE_TOKEN_SLASH_EQUAL:
        case CLIKE_TOKEN_PERCENT_EQUAL:
        case CLIKE_TOKEN_BIT_AND_EQUAL:
        case CLIKE_TOKEN_BIT_OR_EQUAL:
        case CLIKE_TOKEN_BIT_XOR_EQUAL:
        case CLIKE_TOKEN_SHL_EQUAL:
        case CLIKE_TOKEN_SHR_EQUAL:
            return true;
        default:
            return false;
    }
}

static ASTNodeClike *expression(ParserClike *p) {
    ASTNodeClike *left = conditional(p);
    if (!isAssignment(p->current.type)) return left;
    ASTNodeClike *node = newASTNodeClike(TCAST_ASSIGN, p->current);
    advanceParser(p);
    refuseInitialiserList(p);
    setLeftClike(node, left);
    setRightClike(node, expression(p));
    return node;
}

// ---- Statements ----

static ASTNodeClike *statement(ParserClike *p);

// `int a, *b = &x;`, to the end of the declaration but not the ';'. The variables go into `into`.
static void localDeclaration(ParserClike *p, ASTNodeClike *into) {
    BaseType base = baseType(p);
    if (base.defines_struct && check(p, CLIKE_TOKEN_SEMICOLON)) return;
    do {
        ASTNodeClike *decl = declarator(p, &base, TCAST_VAR_DECL);
        if (check(p, CLIKE_TOKEN_LPAREN)) {
            syntaxErrorAt(p, p->current, "a function can only be declared outside other functions");
        }
        initialiser(p, decl);
        addChildClike(into, decl);
    } while (matchToken(p, CLIKE_TOKEN_COMMA));
}

static void blockItem(ParserClike *p, ASTNodeClike *into) {
    if (startsType(p->current.type) || refuseUnknownType(p)) {
        localDeclaration(p, into);
        expectToken(p, CLIKE_TOKEN_SEMICOLON);
    } else {
        addChildClike(into, statement(p));
    }
}

static ASTNodeClike *block(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_COMPOUND, p->current);
    expectToken(p, CLIKE_TOKEN_LBRACE);
    while (!check(p, CLIKE_TOKEN_RBRACE) && !check(p, CLIKE_TOKEN_EOF)) blockItem(p, node);
    expectToken(p, CLIKE_TOKEN_RBRACE);
    return node;
}

static ASTNodeClike *expressionStatement(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_EXPR_STMT, p->current);
    setLeftClike(node, expression(p));
    return node;
}

// The expressions of a for's first or last part, which may be several with commas between them.
static ASTNodeClike *expressionList(ParserClike *p) {
    ASTNodeClike *first = expressionStatement(p);
    if (!check(p, CLIKE_TOKEN_COMMA)) return first;
    ASTNodeClike *list = newASTNodeClike(TCAST_COMPOUND, first->token);
    addChildClike(list, first);
    while (matchToken(p, CLIKE_TOKEN_COMMA)) addChildClike(list, expressionStatement(p));
    return list;
}

static ASTNodeClike *condition(ParserClike *p) {
    expectToken(p, CLIKE_TOKEN_LPAREN);
    ASTNodeClike *node = expression(p);
    expectToken(p, CLIKE_TOKEN_RPAREN);
    return node;
}

static ASTNodeClike *forStatement(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_FOR, p->current);
    advanceParser(p);
    expectToken(p, CLIKE_TOKEN_LPAREN);
    if (startsType(p->current.type) || refuseUnknownType(p)) {
        ASTNodeClike *variables = newASTNodeClike(TCAST_COMPOUND, p->current);
        localDeclaration(p, variables);
        setLeftClike(node, variables);
    } else if (!check(p, CLIKE_TOKEN_SEMICOLON)) {
        setLeftClike(node, expressionList(p));
    }
    expectToken(p, CLIKE_TOKEN_SEMICOLON);
    if (!check(p, CLIKE_TOKEN_SEMICOLON)) setRightClike(node, expression(p));
    expectToken(p, CLIKE_TOKEN_SEMICOLON);
    if (!check(p, CLIKE_TOKEN_RPAREN)) setThirdClike(node, expressionList(p));
    expectToken(p, CLIKE_TOKEN_RPAREN);
    addChildClike(node, statement(p));
    return node;
}

static ASTNodeClike *switchStatement(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_SWITCH, p->current);
    advanceParser(p);
    setLeftClike(node, condition(p));
    expectToken(p, CLIKE_TOKEN_LBRACE);
    ASTNodeClike *branch = NULL;
    while (!check(p, CLIKE_TOKEN_RBRACE) && !check(p, CLIKE_TOKEN_EOF)) {
        ClikeToken token = p->current;
        if (token.type == CLIKE_TOKEN_CASE || token.type == CLIKE_TOKEN_DEFAULT) {
            branch = newASTNodeClike(TCAST_CASE, token);
            advanceParser(p);
            if (token.type == CLIKE_TOKEN_CASE) setLeftClike(branch, conditional(p));
            expectToken(p, CLIKE_TOKEN_COLON);
            addChildClike(node, branch);
        } else if (branch) {
            blockItem(p, branch);
        } else {
            expected(p, "'case' or 'default'");
        }
    }
    expectToken(p, CLIKE_TOKEN_RBRACE);
    return node;
}

static ASTNodeClike *statement(ParserClike *p) {
    refuseDeepNesting(p);
    ClikeToken start = p->current;
    ASTNodeClike *node = NULL;
    switch (start.type) {
        case CLIKE_TOKEN_LBRACE:
            return block(p);
        case CLIKE_TOKEN_SEMICOLON:
            advanceParser(p);
            return newASTNodeClike(TCAST_COMPOUND, start);
        case CLIKE_TOKEN_IF:
            node = newASTNodeClike(TCAST_IF, start);
            advanceParser(p);
            setLeftClike(node, condition(p));
            setRightClike(node, statement(p));
            if (matchToken(p, CLIKE_TOKEN_ELSE)) setThirdClike(node, statement(p));
            return node;
        case CLIKE_TOKEN_WHILE:
            node = newASTNodeClike(TCAST_WHILE, start);
            advanceParser(p);
            setLeftClike(node, condition(p));
            setRightClike(node, statement(p));
            return node;
        case CLIKE_TOKEN_DO:
            node = newASTNodeClike(TCAST_DO_WHILE, start);
            advanceParser(p);
            setRightClike(node, statement(p));
            expectToken(p, CLIKE_TOKEN_WHILE);
            setLeftClike(node, condition(p));
            break;
        case CLIKE_TOKEN_FOR:
            return forStatement(p);
        case CLIKE_TOKEN_SWITCH:
            return switchStatement(p);
        case CLIKE_TOKEN_BREAK:
        case CLIKE_TOKEN_CONTINUE:
            node = newASTNodeClike(start.type == CLIKE_TOKEN_BREAK ? TCAST_BREAK : TCAST_CONTINUE, start);
            advanceParser(p);
            break;
        case CLIKE_TOKEN_RETURN:
            node = newASTNodeClike(TCAST_RETURN, start);
            advanceParser(p);
            if (!check(p, CLIKE_TOKEN_SEMICOLON)) {
                refuseInitialiserList(p);
                setLeftClike(node, expression(p));
            }
            break;
        case CLIKE_TOKEN_JOIN:
            advanceParser(p);
            node = newThreadJoinClike(expression(p));
            node->token = start;
            break;
        case CLIKE_TOKEN_CASE:
        case CLIKE_TOKEN_DEFAULT:
            syntaxErrorAt(p, start, "'%.*s' can only stand directly inside its switch", start.length, start.lexeme);
            return errorNode(p);
        case CLIKE_TOKEN_IMPORT:
            syntaxErrorAt(p, start, "import can only stand outside functions");
            return errorNode(p);
        default:
            if (startsType(start.type)) {
                syntaxErrorAt(p, start, "a declaration needs a block here: { ... }");
                return errorNode(p);
            }
            if (refuseUnknownType(p)) return errorNode(p);
            if (start.type == CLIKE_TOKEN_IDENTIFIER && p->next.type == CLIKE_TOKEN_COLON) {
                syntaxErrorAt(p, start, "labels and goto are not supported; use a loop with break and continue");
                return errorNode(p);
            }
            node = expressionStatement(p);
            break;
    }
    expectToken(p, CLIKE_TOKEN_SEMICOLON);
    return node;
}

// ---- Declarations outside functions ----

static ASTNodeClike *parameters(ParserClike *p) {
    ASTNodeClike *list = newASTNodeClike(TCAST_PARAM, p->current);
    expectToken(p, CLIKE_TOKEN_LPAREN);
    if (check(p, CLIKE_TOKEN_VOID) && p->next.type == CLIKE_TOKEN_RPAREN) advanceParser(p);
    if (!check(p, CLIKE_TOKEN_RPAREN)) {
        do {
            if (check(p, CLIKE_TOKEN_DOT)) {
                syntaxErrorAt(p, p->current, "a variable number of arguments (...) is not supported");
                break;
            }
            BaseType base = baseType(p);
            addChildClike(list, declarator(p, &base, TCAST_PARAM));
        } while (matchToken(p, CLIKE_TOKEN_COMMA));
    }
    expectToken(p, CLIKE_TOKEN_RPAREN);
    return list;
}

static void function(ParserClike *p, ASTNodeClike *node) {
    ClikeToken name = node->token;
    node->type = TCAST_FUN_DECL;
    freeASTClike(node->right);
    node->right = NULL;
    node->is_const = 0;
    if (node->dim_count > 0) syntaxErrorAt(p, name, "a function cannot return an array");
    setLeftClike(node, parameters(p));
    if (node->left->child_count > 0 && tokenIs(&name, "main")) {
        syntaxErrorAt(p, node->left->children[0]->token,
                      "main has no parameters here; paramcount() and paramstr(i) give the program's arguments");
    }
    if (matchToken(p, CLIKE_TOKEN_SEMICOLON)) return;
    if (!check(p, CLIKE_TOKEN_LBRACE)) {
        expected(p, "'{' or ';'");
        return;
    }
    for (int i = 0; i < node->left->child_count; i++) {
        ASTNodeClike *param = node->left->children[i];
        if (param->token.length == 0) syntaxErrorAt(p, param->left->token, "parameter %d has no name", i + 1);
    }
    setRightClike(node, block(p));
}

static void globalDeclaration(ParserClike *p) {
    BaseType base = baseType(p);
    if (base.type.record && matchToken(p, CLIKE_TOKEN_SEMICOLON)) return; // struct S; or struct S {...};
    do {
        ASTNodeClike *decl = declarator(p, &base, TCAST_VAR_DECL);
        addChildClike(p->program, decl);
        if (check(p, CLIKE_TOKEN_LPAREN)) {
            function(p, decl);
            return;
        }
        initialiser(p, decl);
    } while (matchToken(p, CLIKE_TOKEN_COMMA));
    expectToken(p, CLIKE_TOKEN_SEMICOLON);
}

void initParserClike(ParserClike *parser, const char *source) {
    memset(parser, 0, sizeof(*parser));
    clikeInitLexer(&parser->lexer, source);
    parser->current = clikeNextToken(&parser->lexer);
    parser->next = clikeNextToken(&parser->lexer);
}

void freeParserClike(ParserClike *parser) {
    (void)parser; // It holds nothing of its own
}

ASTNodeClike* parseProgramClike(ParserClike *p) {
    p->program = newASTNodeClike(TCAST_PROGRAM, p->current);
    clikeForgetTooDeep();
    while (!check(p, CLIKE_TOKEN_EOF)) {
        if (check(p, CLIKE_TOKEN_IMPORT)) {
            bool directive = p->current.lexeme[0] == '#'; // `#import "x"` needs no ';'
            advanceParser(p);
            ASTNodeClike *path = stringNode(p);
            path->type = TCAST_IMPORT;
            addChildClike(p->program, path);
            if (!directive || check(p, CLIKE_TOKEN_SEMICOLON)) expectToken(p, CLIKE_TOKEN_SEMICOLON);
        } else if (check(p, CLIKE_TOKEN_SEMICOLON)) {
            advanceParser(p);
        } else if (startsType(p->current.type) || refuseUnknownType(p)) {
            globalDeclaration(p);
        } else if (check(p, CLIKE_TOKEN_IDENTIFIER) && p->next.type == CLIKE_TOKEN_LPAREN) {
            syntaxErrorAt(p, p->current, "'%.*s' needs a type in front of it", p->current.length, p->current.lexeme);
        } else {
            expected(p, "a declaration or a function");
        }
    }
    ClikeToken deep;
    if (clikeTooDeep(p->program, &deep)) syntaxErrorAt(p, deep, PSCAL_NESTED_TOO_DEEPLY);
    return p->program;
}
