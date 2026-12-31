#include "clike/parser.h"
#include "common/name_index.h"
#include "core/utils.h"
#include "clike/errors.h"
#include "clike/semantics.h"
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
static PSCAL_THREAD_LOCAL ClikeStruct **structPlaces = NULL; // The same ones, for the index
static PSCAL_THREAD_LOCAL int structRoom = 0;
static PSCAL_THREAD_LOCAL NameIndex structNames;

ClikeStruct *clikeStructByName(const char *name, int length, bool create) {
    for (int i = nameIndexNewest(&structNames, name, (size_t)length); i >= 0; i = nameIndexOlder(&structNames, i)) {
        ClikeStruct *s = structPlaces[i];
        if (strncmp(s->name, name, (size_t)length) == 0 && s->name[length] == '\0') return s;
    }
    if (!create) return NULL;
    ClikeStruct *made = (ClikeStruct*)calloc(1, sizeof(ClikeStruct));
    if (made) made->name = strndup(name, (size_t)length);
    for (int i = nameIndexNewest(&structNames, name, (size_t)length); made && made->name && i >= 0;
         i = nameIndexOlder(&structNames, i)) {
        if (strcasecmp(structPlaces[i]->name, made->name) == 0) made->namesakes++;
    }
    if (structNames.count == structRoom) {
        ClikeStruct **more = (ClikeStruct**)realloc(structPlaces, (size_t)(structRoom + 1) * 2 * sizeof(*more));
        if (more) {
            structPlaces = more;
            structRoom = (structRoom + 1) * 2;
        }
    }
    if (!made || !made->name || structNames.count == structRoom || !nameIndexAdd(&structNames, name, (size_t)length)) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
    structPlaces[structNames.count - 1] = made;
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

// What a name stands for that a program has declared, where that matters to the parser: a type's name, or a name
// that hides one. The innermost comes last.
typedef struct {
    const char *name;
    int length;
    enum { NAME_OTHER, NAME_TYPE, NAME_ENUM } kind; // NAME_ENUM: the X of enum X
    ClikeType type;
    bool is_const;
    bool is_file;        // FILE, whose pointer is CLike's text
    bool is_function;    // typedef int f(int): what a pointer to it points to
    ASTNodeClike *sizes; // An array type's dimensions as they were written, on a node of its own
} KnownName;

static PSCAL_THREAD_LOCAL KnownName *knownNames = NULL;
static PSCAL_THREAD_LOCAL int knownNameCount = 0;
static PSCAL_THREAD_LOCAL int knownNameRoom = 0;
static PSCAL_THREAD_LOCAL int unnamedStructs = 0;
static PSCAL_THREAD_LOCAL bool usesCFiles = false;

bool clikeUsesCFiles(void) {
    return usesCFiles;
}

static KnownName *addKnownName(const ClikeToken *name) {
    if (knownNameCount == knownNameRoom) {
        int room = knownNameRoom ? knownNameRoom * 2 : 32;
        KnownName *grown = (KnownName*)realloc(knownNames, sizeof(KnownName) * (size_t)room);
        if (!grown) {
            fprintf(stderr, "Out of memory\n");
            exit(EXIT_FAILURE);
        }
        knownNames = grown;
        knownNameRoom = room;
    }
    KnownName *added = &knownNames[knownNameCount++];
    memset(added, 0, sizeof(*added));
    added->name = name->lexeme;
    added->length = name->length;
    return added;
}

static void forgetNamesFrom(int count) {
    while (knownNameCount > count) freeASTClike(knownNames[--knownNameCount].sizes);
}

void clikeForgetNames(void) {
    forgetNamesFrom(0);
}

void clikeFreeStructs(void) {
    forgetNamesFrom(0);
    free(knownNames);
    knownNames = NULL;
    knownNameRoom = unnamedStructs = 0;
    usesCFiles = false;
    clikeFreeSignatures();
    while (clike_structs) {
        ClikeStruct *next = clike_structs->next;
        free(clike_structs->name);
        free(clike_structs->alias);
        free(clike_structs);
        clike_structs = next;
    }
    nameIndexFree(&structNames);
    free(structPlaces);
    structPlaces = NULL;
    structRoom = 0;
}

// ---- Tokens and errors ----

static bool tokenIs(const ClikeToken *t, const char *word) {
    return (int)strlen(word) == t->length && strncmp(t->lexeme, word, (size_t)t->length) == 0;
}

/* CLike's own words that C hasn't got. Where a name is due they are a name, as in C, and what a program calls
 * so hides the word: `char *text = ...` or `typedef unsigned char byte`. */
static ClikeTokenType ownWord(const ClikeToken *t) {
    static const struct { const char *word; ClikeTokenType type; } kWords[] = {
        {"str", CLIKE_TOKEN_STR}, {"string", CLIKE_TOKEN_STR}, {"text", CLIKE_TOKEN_TEXT}, {"mstream", CLIKE_TOKEN_MSTREAM},
        {"task", CLIKE_TOKEN_TASK}, {"channel", CLIKE_TOKEN_CHANNEL}, {"byte", CLIKE_TOKEN_BYTE}, {"word", CLIKE_TOKEN_WORD},
        {"uint8", CLIKE_TOKEN_UINT8}, {"uint16", CLIKE_TOKEN_UINT16}, {"uint32", CLIKE_TOKEN_UINT32}, {"uint64", CLIKE_TOKEN_UINT64},
        {"spawn", CLIKE_TOKEN_SPAWN}, {"join", CLIKE_TOKEN_JOIN}, {"import", CLIKE_TOKEN_IMPORT},
    };
    for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); i++) {
        if ((t->type == kWords[i].type || t->type == CLIKE_TOKEN_IDENTIFIER) && tokenIs(t, kWords[i].word)) return kWords[i].type;
    }
    return CLIKE_TOKEN_UNKNOWN;
}

// Makes such a word the name or the word that it is here.
static void settleWord(ClikeToken *t) {
    ClikeTokenType word = ownWord(t);
    if (word == CLIKE_TOKEN_UNKNOWN) return;
    t->type = word;
    for (int i = knownNameCount - 1; i >= 0; i--) {
        const KnownName *known = &knownNames[i];
        if (known->kind == NAME_ENUM || known->length != t->length || strncmp(known->name, t->lexeme, (size_t)t->length) != 0) continue;
        t->type = CLIKE_TOKEN_IDENTIFIER;
        return;
    }
}

static void settleWords(ParserClike *p) {
    settleWord(&p->current);
    settleWord(&p->next);
}

// Where a name is due.
static void wantName(ParserClike *p) {
    if (ownWord(&p->current) != CLIKE_TOKEN_UNKNOWN) p->current.type = CLIKE_TOKEN_IDENTIFIER;
}

static void advanceParser(ParserClike *p) {
    const ClikeToken *passed = &p->current;
    bool runs_on = passed->type == CLIKE_TOKEN_STRING && passed->length > 0 && memchr(passed->lexeme, '\n', (size_t)passed->length);
    p->long_string = runs_on ? passed->line : 0;
    p->current = p->next;
    if (!p->failed) p->next = clikeNextToken(&p->lexer);
    settleWords(p);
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
    char what[16];
    snprintf(what, sizeof(what), "'%s'", clikeTokenTypeToString(type));
    expected(p, what);
}

static ClikeToken expectName(ParserClike *p, const char *what) {
    wantName(p);
    ClikeToken name = p->current;
    if (!matchToken(p, CLIKE_TOKEN_IDENTIFIER)) expected(p, what);
    return name;
}

// ---- Types ----

// The token `ahead` places on from the current one.
static ClikeToken peek(const ParserClike *p, int ahead) {
    if (ahead == 0) return p->current;
    ClikeToken token = p->next;
    ClikeLexer lexer = p->lexer;
    for (int i = 1; i < ahead; i++) {
        token = clikeNextToken(&lexer);
        settleWord(&token);
    }
    return token;
}

static bool isTypeWord(ClikeTokenType t) {
    return clikeTokenTypeToVarType(t) != TYPE_UNKNOWN || t == CLIKE_TOKEN_STRUCT || t == CLIKE_TOKEN_ENUM;
}

static bool startsType(ClikeTokenType t) {
    return isTypeWord(t) || t == CLIKE_TOKEN_CONST;
}

// The types that C's headers name.
static const struct { const char *name; VarType type; } kHeaderTypes[] = {
    {"size_t", TYPE_UINT64}, {"ssize_t", TYPE_INT64}, {"ptrdiff_t", TYPE_INT64}, {"intptr_t", TYPE_INT64},
    {"uintptr_t", TYPE_UINT64}, {"intmax_t", TYPE_INT64}, {"uintmax_t", TYPE_UINT64}, {"int8_t", TYPE_INT8},
    {"int16_t", TYPE_INT16}, {"int32_t", TYPE_INT32}, {"int64_t", TYPE_INT64}, {"uint8_t", TYPE_UINT8},
    {"uint16_t", TYPE_UINT16}, {"uint32_t", TYPE_UINT32}, {"uint64_t", TYPE_UINT64}, {"bool", TYPE_BOOLEAN},
    {"_Bool", TYPE_BOOLEAN}, {"time_t", TYPE_INT64}, {"clock_t", TYPE_INT64}, {"FILE", TYPE_FILE},
};

// The type a name stands for; false when it stands for none here.
static bool namedType(const ClikeToken *name, KnownName *out) {
    if (name->type != CLIKE_TOKEN_IDENTIFIER) return false;
    for (int i = knownNameCount - 1; i >= 0; i--) {
        const KnownName *known = &knownNames[i];
        if (known->kind == NAME_ENUM || known->length != name->length ||
            strncmp(known->name, name->lexeme, (size_t)name->length) != 0) continue;
        *out = *known;
        return known->kind == NAME_TYPE;
    }
    for (size_t i = 0; i < sizeof(kHeaderTypes) / sizeof(kHeaderTypes[0]); i++) {
        if (!tokenIs(name, kHeaderTypes[i].name)) continue;
        memset(out, 0, sizeof(*out));
        out->kind = NAME_TYPE;
        out->type = clikeScalar(kHeaderTypes[i].type);
        out->is_file = kHeaderTypes[i].type == TYPE_FILE;
        return true;
    }
    return false;
}

// C's words that are ordinary names to the lexer, so that a program may have a variable called `inline`.
typedef enum {
    WORD_NONE, WORD_UNSIGNED, WORD_SIGNED, WORD_SHORT, WORD_UNION, WORD_STATIC, WORD_EXTERN, WORD_TYPEDEF, WORD_IGNORED
} SoftWord;

static SoftWord softWordNamed(const ClikeToken *t) {
    static const struct { const char *word; SoftWord is; } kWords[] = {
        {"unsigned", WORD_UNSIGNED}, {"signed", WORD_SIGNED}, {"short", WORD_SHORT}, {"union", WORD_UNION},
        {"static", WORD_STATIC}, {"extern", WORD_EXTERN}, {"typedef", WORD_TYPEDEF}, {"register", WORD_IGNORED},
        {"volatile", WORD_IGNORED}, {"inline", WORD_IGNORED}, {"restrict", WORD_IGNORED}, {"auto", WORD_IGNORED},
        {"_Noreturn", WORD_IGNORED},
    };
    if (t->type != CLIKE_TOKEN_IDENTIFIER) return WORD_NONE;
    for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); i++) {
        if (tokenIs(t, kWords[i].word)) return kWords[i].is;
    }
    return WORD_NONE;
}

// Which of them the token `ahead` is, if it is one there: what follows shows it.
static SoftWord softWord(const ParserClike *p, int ahead) {
    ClikeToken token = peek(p, ahead);
    SoftWord word = softWordNamed(&token);
    KnownName hidden;
    if (word == WORD_NONE) return WORD_NONE;
    memset(&hidden, 0, sizeof(hidden));
    if (!namedType(&token, &hidden) && hidden.name) return WORD_NONE; // The program has a variable of that name
    ClikeTokenType after = peek(p, ahead + 1).type;
    if (word == WORD_UNION) return after == CLIKE_TOKEN_IDENTIFIER || after == CLIKE_TOKEN_LBRACE ? word : WORD_NONE;
    if (after == CLIKE_TOKEN_IDENTIFIER || startsType(after) || after == CLIKE_TOKEN_STAR) return word;
    bool sign = word == WORD_UNSIGNED || word == WORD_SIGNED || word == WORD_SHORT;
    return sign && (after == CLIKE_TOKEN_RPAREN || after == CLIKE_TOKEN_LBRACKET || after == CLIKE_TOKEN_COMMA ||
                    (after == CLIKE_TOKEN_LPAREN && peek(p, ahead + 2).type == CLIKE_TOKEN_STAR)) ? word : WORD_NONE;
}

// Whether a type begins with the token `ahead`.
static bool typeStartsAt(const ParserClike *p, int ahead) {
    ClikeToken token = peek(p, ahead);
    if (startsType(token.type)) return true;
    if (token.type != CLIKE_TOKEN_IDENTIFIER) return false;
    if (softWord(p, ahead) != WORD_NONE) return true;
    KnownName type;
    if (!namedType(&token, &type)) return false;
    ClikeTokenType after = peek(p, ahead + 1).type;
    if (after == CLIKE_TOKEN_LPAREN) return type.name || peek(p, ahead + 2).type == CLIKE_TOKEN_STAR; // bool(x) is a call
    return after != CLIKE_TOKEN_COLON && after != CLIKE_TOKEN_EQUAL && after != CLIKE_TOKEN_DOT;
}

// Remembers the name of a variable or a function, if it is a type's name or one of C's words elsewhere.
static void noteName(ParserClike *p, const ClikeToken *name) {
    KnownName type;
    if (name->length == 0) return;
    if (!namedType(name, &type) && softWordNamed(name) == WORD_NONE && ownWord(name) == CLIKE_TOKEN_UNKNOWN) return;
    addKnownName(name);
    settleWords(p);
}

// A name where a declaration would have its type: `Foo x`, `Foo *x = ...`. Reports it and returns true.
static bool refuseUnknownType(ParserClike *p) {
    if (!check(p, CLIKE_TOKEN_IDENTIFIER) || tokenIs(&p->current, "goto")) return false;
    ClikeTokenType after = p->next.type;
    bool declares = after == CLIKE_TOKEN_IDENTIFIER || startsType(after);
    if (!declares && after == CLIKE_TOKEN_STAR) {
        ClikeTokenType then = peek(p, 3).type;
        declares = peek(p, 2).type == CLIKE_TOKEN_IDENTIFIER &&
                   (then == CLIKE_TOKEN_EQUAL || then == CLIKE_TOKEN_SEMICOLON || then == CLIKE_TOKEN_COMMA);
    }
    if (!declares) return false;
    syntaxErrorAt(p, p->current, "unknown type '%.*s'", p->current.length, p->current.lexeme);
    return true;
}

typedef struct {
    ClikeType type;
    ClikeToken token;    // As written, for the tree dump
    bool is_const;
    bool alone;          // A struct, union or enum: `struct S {...};` declares no variable
    bool is_typedef;
    bool is_static;
    bool is_extern;
    bool is_file;
    bool is_function;
    ClikeStruct *unnamed;       // A struct without a name that is defined here
    const ASTNodeClike *sizes;  // The dimensions of an array type (not owned)
} BaseType;

static ASTNodeClike *expression(ParserClike *p);
static ASTNodeClike *fullExpression(ParserClike *p);
static ASTNodeClike *conditional(ParserClike *p);
static ASTNodeClike *unary(ParserClike *p);
static ASTNodeClike *postfix(ParserClike *p, ASTNodeClike *node);
static ASTNodeClike *parameters(ParserClike *p);
static void structBody(ParserClike *p, ClikeStruct *record, ClikeToken name);

static ASTNodeClike *wholeNumber(ClikeToken at, long long value) {
    at.type = CLIKE_TOKEN_NUMBER;
    at.lexeme = value ? "1" : "0";
    at.length = 1;
    at.int_val = value;
    at.number_type = TYPE_INT32;
    ASTNodeClike *node = newASTNodeClike(TCAST_NUMBER, at);
    clikeSetType(node, clikeScalar(TYPE_INT32));
    return node;
}

// `enum X {A, B = 5}` or `enum X`, behind the word. Its names go where the declaration is.
static void enumType(ParserClike *p, BaseType *base) {
    wantName(p);
    ClikeToken tag = p->current;
    bool named = matchToken(p, CLIKE_TOKEN_IDENTIFIER);
    base->type = clikeScalar(TYPE_INT32);
    base->alone = true;
    if (named) base->token = tag;
    if (!check(p, CLIKE_TOKEN_LBRACE)) {
        if (!named) {
            expected(p, "a name or '{' after 'enum'");
            return;
        }
        for (int i = knownNameCount - 1; i >= 0; i--) {
            const KnownName *known = &knownNames[i];
            if (known->kind == NAME_ENUM && known->length == tag.length && strncmp(known->name, tag.lexeme, (size_t)tag.length) == 0) return;
        }
        syntaxErrorAt(p, tag, "enum '%.*s' is not defined", tag.length, tag.lexeme);
        return;
    }
    if (named) addKnownName(&tag)->kind = NAME_ENUM;
    advanceParser(p);
    bool first = true;
    do {
        if (!first && check(p, CLIKE_TOKEN_RBRACE)) break;
        ASTNodeClike *constant = newASTNodeClike(TCAST_ENUM_CONST, expectName(p, "a name"));
        clikeSetType(constant, clikeScalar(TYPE_INT32));
        if (matchToken(p, CLIKE_TOKEN_EQUAL)) setLeftClike(constant, conditional(p));
        else if (first) setLeftClike(constant, wholeNumber(constant->token, 0));
        noteName(p, &constant->token);
        addChildClike(p->into, constant);
        first = false;
    } while (matchToken(p, CLIKE_TOKEN_COMMA));
    expectToken(p, CLIKE_TOKEN_RBRACE);
}

// `struct X {...}`, `union X`, `struct {...}`, behind the word.
static void recordType(ParserClike *p, BaseType *base, bool is_union) {
    wantName(p);
    ClikeToken name = p->current;
    char made_up[16];
    bool named = matchToken(p, CLIKE_TOKEN_IDENTIFIER);
    if (!named) {
        if (!check(p, CLIKE_TOKEN_LBRACE)) {
            expected(p, is_union ? "a name or '{' after 'union'" : "a name or '{' after 'struct'");
            return;
        }
        snprintf(made_up, sizeof(made_up), "%d", ++unnamedStructs);
    }
    base->token = name;
    base->alone = true;
    base->type = clikeScalar(TYPE_RECORD);
    ClikeStruct *record = named ? clikeStructByName(name.lexeme, name.length, true) : clikeStructByName(made_up, (int)strlen(made_up), true);
    base->type.record = record;
    record->unnamed = !named;
    if (!named) base->unnamed = record;
    if (record->decl || record->met) {
        if (record->is_union != is_union) {
            syntaxErrorAt(p, name, "'%s' is a %s, not a %s", record->name, record->is_union ? "union" : "struct",
                          is_union ? "union" : "struct");
        }
    }
    record->is_union = is_union;
    record->met = true;
    if (check(p, CLIKE_TOKEN_LBRACE)) structBody(p, record, name);
}

static VarType numberTypeOf(VarType plain, SoftWord sign, bool is_short, int longs) {
    bool is_unsigned = sign == WORD_UNSIGNED;
    if (plain == TYPE_DOUBLE) return longs ? TYPE_LONG_DOUBLE : TYPE_DOUBLE;
    if (plain == TYPE_CHAR) return sign == WORD_SIGNED ? TYPE_INT8 : TYPE_CHAR; // A char has no sign here
    if (is_short) return is_unsigned ? TYPE_UINT16 : TYPE_INT16;
    if (longs) return is_unsigned ? TYPE_UINT64 : TYPE_INT64;
    return is_unsigned ? TYPE_UINT32 : TYPE_INT32;
}

// All that stands in front of the names of a declaration, whose words can come in any order.
static BaseType baseType(ParserClike *p) {
    refuseDeepNesting(p);
    BaseType base;
    memset(&base, 0, sizeof(base));
    base.type = clikeScalar(TYPE_INT32);
    base.token = p->current;
    bool any = false, number = true, is_short = false; // number: only words that go together so far
    VarType plain = TYPE_UNKNOWN;
    SoftWord sign = WORD_NONE;
    int longs = 0;
    while (1) {
        ClikeToken at = p->current;
        ClikeTokenType word = at.type;
        SoftWord soft = softWord(p, 0);
        KnownName type;
        if (word == CLIKE_TOKEN_CONST) {
            base.is_const = true;
        } else if (soft == WORD_IGNORED) {
            ;
        } else if (soft == WORD_STATIC) {
            base.is_static = true;
        } else if (soft == WORD_EXTERN) {
            base.is_extern = true;
        } else if (soft == WORD_TYPEDEF) {
            base.is_typedef = true;
        } else if (soft == WORD_UNION || word == CLIKE_TOKEN_STRUCT || word == CLIKE_TOKEN_ENUM) {
            if (any) break;
            advanceParser(p);
            if (word == CLIKE_TOKEN_ENUM) enumType(p, &base);
            else recordType(p, &base, soft == WORD_UNION);
            any = true;
            number = false;
            continue;
        } else if (number && (soft == WORD_UNSIGNED || soft == WORD_SIGNED) && sign == WORD_NONE) {
            sign = soft;
            if (!any) base.token = at;
            any = true;
        } else if (number && soft == WORD_SHORT && !is_short && !longs) {
            is_short = true;
            if (!any) base.token = at;
            any = true;
        } else if (number && word == CLIKE_TOKEN_LONG && !is_short && longs < 2) {
            longs++;
            if (!any) base.token = at;
            if (longs == 2) base.token.type = CLIKE_TOKEN_LONG_LONG;
            any = true;
        } else if (number && plain == TYPE_UNKNOWN &&
                   (word == CLIKE_TOKEN_INT || word == CLIKE_TOKEN_CHAR || (word == CLIKE_TOKEN_DOUBLE && longs < 2))) {
            plain = clikeTokenTypeToVarType(word);
            if ((plain == TYPE_CHAR && (is_short || longs)) || (plain == TYPE_DOUBLE && (is_short || sign != WORD_NONE))) break;
            if (!any) base.token = at;
            if (word == CLIKE_TOKEN_DOUBLE && longs) base.token.type = CLIKE_TOKEN_LONG_DOUBLE;
            any = true;
        } else if (!any && isTypeWord(word)) {
            base.token = at;
            base.type = clikeScalar(clikeTokenTypeToVarType(word));
            any = true;
            number = false;
        } else if (!any && typeStartsAt(p, 0) && namedType(&at, &type)) {
            base.token = at;
            base.type = type.type;
            base.is_const = base.is_const || type.is_const;
            base.is_file = type.is_file;
            base.is_function = type.is_function;
            base.sizes = type.sizes;
            if (type.is_file) usesCFiles = true;
            any = true;
            number = false;
        } else {
            break;
        }
        advanceParser(p);
    }
    if (!any) {
        if (!refuseUnknownType(p)) expected(p, "a type");
    } else if (number) {
        base.type = clikeScalar(numberTypeOf(plain, sign, is_short, longs));
    }
    return base;
}

static ASTNodeClike *typeNameNode(const BaseType *base) {
    ASTNodeClike *node = newASTNodeClike(TCAST_IDENTIFIER, base->token);
    clikeSetType(node, clikeScalar(base->type.base));
    return node;
}

// What stands around a declared name, from the name outwards: int *(*f[3])(int) is an array of pointers to
// functions that return a pointer.
#define MOST_PARTS 32

typedef struct {
    char kind;                // '*', '[' or '('
    bool is_const;            // *const
    ASTNodeClike *size;       // NULL for []
    ASTNodeClike *parameters;
} ShapePart;

typedef struct {
    ClikeToken name;          // length 0: there is none
    ShapePart parts[MOST_PARTS];
    int count;
} Shape;

static ShapePart *addPart(ParserClike *p, Shape *shape, char kind) {
    static PSCAL_THREAD_LOCAL ShapePart spare;
    if (shape->count == MOST_PARTS) {
        syntaxErrorAt(p, p->current, "this type is too complicated");
        memset(&spare, 0, sizeof(spare));
        return &spare;
    }
    ShapePart *part = &shape->parts[shape->count++];
    memset(part, 0, sizeof(*part));
    part->kind = kind;
    return part;
}

static void shapeParts(ParserClike *p, Shape *shape, bool needs_name) {
    refuseDeepNesting(p);
    bool is_const[MOST_PARTS];
    int stars = 0;
    while (check(p, CLIKE_TOKEN_STAR) && stars < MOST_PARTS) {
        advanceParser(p);
        is_const[stars] = false;
        while (check(p, CLIKE_TOKEN_CONST) || softWord(p, 0) == WORD_IGNORED ||
               (softWordNamed(&p->current) == WORD_IGNORED && p->next.type != CLIKE_TOKEN_EQUAL && !needs_name)) {
            if (check(p, CLIKE_TOKEN_CONST)) is_const[stars] = true;
            advanceParser(p);
        }
        stars++;
    }
    wantName(p);
    ClikeTokenType after = p->next.type;
    if (check(p, CLIKE_TOKEN_LPAREN) && (after == CLIKE_TOKEN_STAR || after == CLIKE_TOKEN_LPAREN ||
                                         (after == CLIKE_TOKEN_IDENTIFIER && !typeStartsAt(p, 1)))) {
        advanceParser(p);
        shapeParts(p, shape, needs_name);
        expectToken(p, CLIKE_TOKEN_RPAREN);
    } else if (check(p, CLIKE_TOKEN_IDENTIFIER)) {
        shape->name = p->current;
        advanceParser(p);
    } else if (needs_name) {
        expected(p, "a name");
    }
    while (1) {
        if (matchToken(p, CLIKE_TOKEN_LBRACKET)) {
            while (check(p, CLIKE_TOKEN_CONST) || softWord(p, 0) == WORD_STATIC) advanceParser(p); // int a[static 3]
            ASTNodeClike *size = check(p, CLIKE_TOKEN_RBRACKET) ? NULL : conditional(p);
            addPart(p, shape, '[')->size = size;
            expectToken(p, CLIKE_TOKEN_RBRACKET);
        } else if (check(p, CLIKE_TOKEN_LPAREN)) {
            ASTNodeClike *list = parameters(p);
            addPart(p, shape, '(')->parameters = list;
        } else {
            break;
        }
    }
    while (stars > 0) addPart(p, shape, '*')->is_const = is_const[--stars];
}

static Shape shapeOf(ParserClike *p, bool needs_name) {
    Shape shape;
    memset(&shape, 0, sizeof(shape));
    shape.name = p->current;
    shape.name.type = CLIKE_TOKEN_IDENTIFIER;
    shape.name.lexeme = "";
    shape.name.length = 0;
    shapeParts(p, &shape, needs_name);
    return shape;
}

// Puts a dimension in front of those that a declaration has.
static void addDimension(ParserClike *p, ASTNodeClike *node, ClikeType *type, ASTNodeClike *size) {
    ASTNodeClike **grown = type->dims < CLIKE_MAX_DIMS
        ? (ASTNodeClike**)realloc(node->array_dim_exprs, sizeof(ASTNodeClike*) * (size_t)(type->dims + 1)) : NULL;
    if (!grown) {
        syntaxErrorAt(p, p->current, "an array has at most %d dimensions", CLIKE_MAX_DIMS);
        freeASTClike(size);
        return;
    }
    memmove(grown + 1, grown, sizeof(ASTNodeClike*) * (size_t)type->dims);
    grown[0] = size;
    if (size) size->parent = node;
    node->array_dim_exprs = grown;
    node->dim_count = ++type->dims;
}

static ClikeType functionType(ClikeType result, const ASTNodeClike *list) {
    ClikeType types[CLIKE_MAX_PARAMETERS];
    int count = list->child_count < CLIKE_MAX_PARAMETERS ? list->child_count : CLIKE_MAX_PARAMETERS;
    for (int i = 0; i < count; i++) {
        types[i] = list->children[i]->ctype;
        if (types[i].dims == 1 && !types[i].whole) { // An array parameter is a pointer
            types[i].dims = 0;
            types[i] = clikePointerTo(types[i]);
        } else if (types[i].dims > 1) {
            types[i].whole = true;
        }
    }
    return clikeFunctionType(result, types, count, list->has_value);
}

/* The type of a name: what `base` says, with the parts of `shape` from `first` on put around it. The dimensions
 * go to `node`. *is_function: it is a function, and not a pointer to one. */
static void applyShape(ParserClike *p, const BaseType *base, const Shape *shape, int first, ASTNodeClike *node, bool *is_function) {
    ClikeType type = base->type;
    bool is_const = base->is_const, function = base->is_function, file = base->is_file;
    const char *wrong = NULL;
    if (base->sizes) {
        type.dims = 0;
        for (int i = base->sizes->dim_count - 1; i >= 0; i--) {
            ASTNodeClike *size = base->sizes->array_dim_exprs[i];
            addDimension(p, node, &type, size ? cloneASTClike(size) : NULL);
        }
    }
    for (int i = shape->count - 1; i >= first && !wrong; i--) {
        const ShapePart *part = &shape->parts[i];
        if (part->kind == '*') {
            if (file && !type.pointer && type.dims == 0) {
                file = false; // FILE * is the VM's file itself
            } else if (function) {
                function = false;
            } else if (type.whole) {
                wrong = "a pointer to a pointer to an array is not supported";
            } else if (type.dims > 0) {
                // int (*m)[4] is what a parameter int m[][4] is: a pointer to the whole of an array of rows
                addDimension(p, node, &type, NULL);
                type.whole = true;
                type.const_target = is_const;
            } else {
                type = clikePointerTo(type);
                type.const_target = is_const;
            }
            is_const = part->is_const;
        } else if (part->kind == '[') {
            if (function) wrong = "an array cannot hold functions, only pointers to them";
            else if (type.whole) wrong = "an array of pointers to arrays is not supported";
            else addDimension(p, node, &type, part->size);
        } else {
            if (function) wrong = "a function cannot return a function, only a pointer to one";
            else if (type.dims > 0 && !type.whole) wrong = "a function cannot return an array";
            else if (type.whole) wrong = "a function that returns a pointer to an array is not supported";
            else type = functionType(type, part->parameters);
            function = true;
            is_const = false;
        }
    }
    if (wrong) syntaxErrorAt(p, shape->name, "%s", wrong);
    for (int i = first; i < shape->count; i++) freeASTClike(shape->parts[i].parameters);
    node->is_const = is_const;
    clikeSetType(node, type);
    if (is_function) *is_function = function;
}

// One variable, field or parameter of the declaration that `base` starts.
static ASTNodeClike *declared(ParserClike *p, const BaseType *base, const Shape *shape, ASTNodeTypeClike kind) {
    ASTNodeClike *node = newASTNodeClike(kind, shape->name);
    bool function = false;
    applyShape(p, base, shape, 0, node, &function);
    if (function && kind != TCAST_PARAM) syntaxErrorAt(p, shape->name, "a function cannot stand here");
    if (kind == TCAST_PARAM) setLeftClike(node, typeNameNode(base));
    else setRightClike(node, typeNameNode(base));
    node->is_static = base->is_static;
    node->is_extern = base->is_extern;
    return node;
}

static void addTypeName(ParserClike *p, const BaseType *base, const Shape *shape) {
    ASTNodeClike *sizes = newASTNodeClike(TCAST_VAR_DECL, shape->name);
    KnownName type;
    memset(&type, 0, sizeof(type));
    applyShape(p, base, shape, 0, sizes, &type.is_function);
    KnownName *added = addKnownName(&shape->name);
    added->kind = NAME_TYPE;
    added->type = sizes->ctype;
    added->is_const = sizes->is_const != 0;
    added->is_function = type.is_function;
    added->is_file = base->is_file && shape->count == 0;
    if (sizes->dim_count > 0) added->sizes = sizes;
    else freeASTClike(sizes);
    if (base->unnamed && shape->count == 0 && !base->unnamed->alias) {
        base->unnamed->alias = strndup(shape->name.lexeme, (size_t)shape->name.length);
    }
}

// {1, {2, 3}, .x = 4, [5] = 6}
static ASTNodeClike *initialiserList(ParserClike *p) {
    refuseDeepNesting(p);
    ASTNodeClike *list = newASTNodeClike(TCAST_INIT_LIST, p->current);
    expectToken(p, CLIKE_TOKEN_LBRACE);
    while (!check(p, CLIKE_TOKEN_RBRACE) && !check(p, CLIKE_TOKEN_EOF)) {
        ASTNodeClike *place = NULL;
        while (check(p, CLIKE_TOKEN_DOT) || check(p, CLIKE_TOKEN_LBRACKET)) {
            ClikeToken at = p->current;
            advanceParser(p);
            if (!place) place = newASTNodeClike(TCAST_DESIGNATED, at);
            if (at.type == CLIKE_TOKEN_DOT) {
                addChildClike(place, newASTNodeClike(TCAST_MEMBER, expectName(p, "a field name")));
            } else {
                ASTNodeClike *index = newASTNodeClike(TCAST_ARRAY_ACCESS, at);
                setLeftClike(index, conditional(p));
                addChildClike(place, index);
                expectToken(p, CLIKE_TOKEN_RBRACKET);
            }
        }
        if (place) expectToken(p, CLIKE_TOKEN_EQUAL);
        ASTNodeClike *value = check(p, CLIKE_TOKEN_LBRACE) ? initialiserList(p) : expression(p);
        if (place) setLeftClike(place, value);
        addChildClike(list, place ? place : value);
        if (!matchToken(p, CLIKE_TOKEN_COMMA)) break;
    }
    expectToken(p, CLIKE_TOKEN_RBRACE);
    return list;
}

static void initialiser(ParserClike *p, ASTNodeClike *decl) {
    if (!matchToken(p, CLIKE_TOKEN_EQUAL)) return;
    setLeftClike(decl, check(p, CLIKE_TOKEN_LBRACE) ? initialiserList(p) : expression(p));
}

static void structBody(ParserClike *p, ClikeStruct *record, ClikeToken name) {
    if (record->decl) {
        syntaxErrorAt(p, name, "redefinition of %s '%s'", record->is_union ? "union" : "struct", record->name);
        return;
    }
    ASTNodeClike *node = newASTNodeClike(TCAST_STRUCT_DECL, name);
    clikeSetType(node, clikeScalar(TYPE_RECORD));
    node->ctype.record = record;
    record->decl = node;
    expectToken(p, CLIKE_TOKEN_LBRACE);
    while (!check(p, CLIKE_TOKEN_RBRACE) && !check(p, CLIKE_TOKEN_EOF)) {
        BaseType base = baseType(p);
        if (base.is_typedef || base.is_static || base.is_extern) syntaxErrorAt(p, base.token, "a field cannot be typedef, static or extern");
        if (base.alone && check(p, CLIKE_TOKEN_SEMICOLON)) {
            advanceParser(p);
            // struct { union {...}; }: the inner one's fields are reached as the outer one's
            if (base.unnamed) {
                Shape nameless;
                memset(&nameless, 0, sizeof(nameless));
                nameless.name = base.token;
                nameless.name.lexeme = "";
                nameless.name.length = 0;
                addChildClike(node, declared(p, &base, &nameless, TCAST_VAR_DECL));
            }
            continue;
        }
        do {
            Shape shape = shapeOf(p, true);
            addChildClike(node, declared(p, &base, &shape, TCAST_VAR_DECL));
            if (check(p, CLIKE_TOKEN_COLON)) syntaxErrorAt(p, p->current, "a field of a number of bits is not supported; leave the ': n' out");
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

static ASTNodeClike *primary(ParserClike *p) {
    ClikeToken token = p->current;
    switch (token.type) {
        case CLIKE_TOKEN_SPAWN:
            return spawnNode(p);
        case CLIKE_TOKEN_LPAREN: {
            advanceParser(p);
            ASTNodeClike *inner = fullExpression(p);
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
            if ((tokenIs(&token, "__func__") || tokenIs(&token, "__FUNCTION__")) && p->function.length > 0) {
                ASTNodeClike *node = newASTNodeClike(TCAST_STRING, p->function);
                node->token.type = CLIKE_TOKEN_STRING;
                clikeSetType(node, clikeScalar(TYPE_UNICODE_STRING));
                return postfix(p, node);
            }
            if (check(p, CLIKE_TOKEN_LPAREN)) return postfix(p, callNode(p, token));
            return postfix(p, newASTNodeClike(TCAST_IDENTIFIER, token));
        default:
            expected(p, "an expression");
            return errorNode(p);
    }
}

// ++ and -- as the assignment they are: `x += 1`, whose value for the postfix form is the old x.
static ASTNodeClike *stepNode(ClikeToken op, ASTNodeClike *target, bool value_before) {
    ASTNodeClike *node = newASTNodeClike(TCAST_ASSIGN, op);
    setLeftClike(node, target);
    setRightClike(node, wholeNumber(op, 1));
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
                addChildClike(access, fullExpression(p));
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
            // What gives a function's address is called: (*f)(x), table[i](x), s.f(x)
            while (node->type == TCAST_DEREF && node->left->type == TCAST_IDENTIFIER) {
                ASTNodeClike *name = node->left;
                node->left = NULL;
                freeASTClike(node);
                name->parent = NULL;
                node = name;
            }
            ASTNodeClike *called = callNode(p, node->type == TCAST_IDENTIFIER ? node->token : op);
            if (node->type == TCAST_IDENTIFIER) freeASTClike(node);
            else setLeftClike(called, node);
            node = called;
        } else {
            return node;
        }
    }
}

// A type in parentheses, for a cast or sizeof; the node has no operand yet.
static ASTNodeClike *typeInParens(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_CAST, p->current);
    expectToken(p, CLIKE_TOKEN_LPAREN);
    BaseType base = baseType(p);
    Shape shape = shapeOf(p, false);
    bool function = false;
    applyShape(p, &base, &shape, 0, node, &function);
    if (function) syntaxErrorAt(p, base.token, "a function's type cannot stand here");
    node->is_const = 0;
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
            bool type = check(p, CLIKE_TOKEN_LPAREN) && typeStartsAt(p, 1);
            setLeftClike(node, type ? typeInParens(p) : unary(p));
            return node;
        }
        case CLIKE_TOKEN_LPAREN:
            if (typeStartsAt(p, 1)) {
                ASTNodeClike *cast = typeInParens(p);
                if (check(p, CLIKE_TOKEN_LBRACE)) { // (struct P){1, 2}
                    setLeftClike(cast, initialiserList(p));
                    return postfix(p, cast);
                }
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
    setRightClike(node, fullExpression(p));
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
    setLeftClike(node, left);
    setRightClike(node, expression(p));
    return node;
}

// With the comma operator, which can stand wherever a comma can mean nothing else.
static ASTNodeClike *fullExpression(ParserClike *p) {
    ASTNodeClike *left = expression(p);
    while (check(p, CLIKE_TOKEN_COMMA)) {
        ASTNodeClike *node = newASTNodeClike(TCAST_COMMA, p->current);
        advanceParser(p);
        setLeftClike(node, left);
        setRightClike(node, expression(p));
        left = node;
    }
    return left;
}

// ---- Statements ----

static ASTNodeClike *statement(ParserClike *p);

static bool function(ParserClike *p, const BaseType *base, Shape *shape);

/* `int a, *b = &x;`, to the end of the declaration but not the ';'. The variables go into `into`. True when it was
 * a function with its body, behind which there is no ';'. */
static bool declaration(ParserClike *p, ASTNodeClike *into) {
    BaseType base = baseType(p);
    if (base.alone && check(p, CLIKE_TOKEN_SEMICOLON)) return false; // struct S; or enum {A, B};
    do {
        Shape shape = shapeOf(p, true);
        if (base.is_typedef) {
            addTypeName(p, &base, &shape);
            continue;
        }
        noteName(p, &shape.name);
        if (shape.count > 0 && shape.parts[0].kind == '(') {
            if (function(p, &base, &shape)) return true;
            continue;
        }
        ASTNodeClike *decl = declared(p, &base, &shape, TCAST_VAR_DECL);
        initialiser(p, decl);
        addChildClike(into, decl);
    } while (matchToken(p, CLIKE_TOKEN_COMMA));
    return false;
}

static void localDeclaration(ParserClike *p, ASTNodeClike *into) {
    ASTNodeClike *outer = p->into;
    p->into = into;
    declaration(p, into);
    p->into = outer;
}

static bool startsDeclaration(ParserClike *p) {
    return typeStartsAt(p, 0) || refuseUnknownType(p);
}

static void blockItem(ParserClike *p, ASTNodeClike *into) {
    if (startsDeclaration(p)) {
        localDeclaration(p, into);
        expectToken(p, CLIKE_TOKEN_SEMICOLON);
    } else {
        addChildClike(into, statement(p));
    }
}

static ASTNodeClike *block(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_COMPOUND, p->current);
    int names = knownNameCount;
    expectToken(p, CLIKE_TOKEN_LBRACE);
    while (!check(p, CLIKE_TOKEN_RBRACE) && !check(p, CLIKE_TOKEN_EOF)) blockItem(p, node);
    forgetNamesFrom(names);
    settleWords(p); // Before the token behind the '}' is looked at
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
    ASTNodeClike *node = fullExpression(p);
    expectToken(p, CLIKE_TOKEN_RPAREN);
    return node;
}

static ASTNodeClike *forStatement(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_FOR, p->current);
    int names = knownNameCount;
    advanceParser(p);
    expectToken(p, CLIKE_TOKEN_LPAREN);
    if (startsDeclaration(p)) {
        ASTNodeClike *variables = newASTNodeClike(TCAST_COMPOUND, p->current);
        localDeclaration(p, variables);
        setLeftClike(node, variables);
    } else if (!check(p, CLIKE_TOKEN_SEMICOLON)) {
        setLeftClike(node, expressionList(p));
    }
    expectToken(p, CLIKE_TOKEN_SEMICOLON);
    if (!check(p, CLIKE_TOKEN_SEMICOLON)) setRightClike(node, fullExpression(p));
    expectToken(p, CLIKE_TOKEN_SEMICOLON);
    if (!check(p, CLIKE_TOKEN_RPAREN)) setThirdClike(node, expressionList(p));
    expectToken(p, CLIKE_TOKEN_RPAREN);
    addChildClike(node, statement(p));
    forgetNamesFrom(names);
    settleWords(p);
    return node;
}

static ASTNodeClike *switchStatement(ParserClike *p) {
    ASTNodeClike *node = newASTNodeClike(TCAST_SWITCH, p->current);
    advanceParser(p);
    setLeftClike(node, condition(p));
    int names = knownNameCount;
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
    forgetNamesFrom(names);
    settleWords(p);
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
                setLeftClike(node, fullExpression(p));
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
            if (start.type == CLIKE_TOKEN_IDENTIFIER && p->next.type == CLIKE_TOKEN_COLON) {
                node = newASTNodeClike(TCAST_LABEL, start);
                advanceParser(p);
                advanceParser(p);
                // A declaration behind a label is the next thing in the block
                if (!check(p, CLIKE_TOKEN_RBRACE) && !check(p, CLIKE_TOKEN_CASE) && !check(p, CLIKE_TOKEN_DEFAULT) &&
                    !typeStartsAt(p, 0)) setLeftClike(node, statement(p));
                return node;
            }
            if (tokenIs(&start, "goto") && p->next.type == CLIKE_TOKEN_IDENTIFIER) {
                advanceParser(p);
                p->uses_goto = true;
                node = newASTNodeClike(TCAST_GOTO, p->current);
                advanceParser(p);
                break;
            }
            if (typeStartsAt(p, 0)) {
                syntaxErrorAt(p, start, "a declaration needs a block here: { ... }");
                return errorNode(p);
            }
            if (refuseUnknownType(p)) return errorNode(p);
            node = newASTNodeClike(TCAST_EXPR_STMT, start);
            setLeftClike(node, fullExpression(p));
            break;
    }
    expectToken(p, CLIKE_TOKEN_SEMICOLON);
    return node;
}

// ---- Declarations outside functions ----

// `(int a, char *b)`. has_value: there is nothing between the parentheses, which leaves the parameters open.
static ASTNodeClike *parameters(ParserClike *p) {
    ASTNodeClike *list = newASTNodeClike(TCAST_PARAM, p->current);
    int names = knownNameCount;
    expectToken(p, CLIKE_TOKEN_LPAREN);
    if (check(p, CLIKE_TOKEN_VOID) && p->next.type == CLIKE_TOKEN_RPAREN) advanceParser(p);
    else list->has_value = check(p, CLIKE_TOKEN_RPAREN);
    if (!check(p, CLIKE_TOKEN_RPAREN)) {
        do {
            if (check(p, CLIKE_TOKEN_DOT)) {
                syntaxErrorAt(p, p->current, "a variable number of arguments (...) is not supported");
                break;
            }
            if (list->child_count == CLIKE_MAX_PARAMETERS) {
                syntaxErrorAt(p, p->current, "a function has at most %d parameters", CLIKE_MAX_PARAMETERS);
                break;
            }
            BaseType base = baseType(p);
            if (base.is_typedef || base.is_static || base.is_extern) syntaxErrorAt(p, base.token, "a parameter cannot be typedef, static or extern");
            Shape shape = shapeOf(p, false);
            noteName(p, &shape.name);
            addChildClike(list, declared(p, &base, &shape, TCAST_PARAM));
        } while (matchToken(p, CLIKE_TOKEN_COMMA));
    }
    forgetNamesFrom(names);
    settleWords(p);
    expectToken(p, CLIKE_TOKEN_RPAREN);
    return list;
}

// A function, or its declaration; true when it has a body.
static bool function(ParserClike *p, const BaseType *base, Shape *shape) {
    ASTNodeClike *node = newASTNodeClike(TCAST_FUN_DECL, shape->name);
    ASTNodeClike *list = shape->parts[0].parameters;
    setLeftClike(node, list);
    bool gives_function = false;
    applyShape(p, base, shape, 1, node, &gives_function);
    if (gives_function) syntaxErrorAt(p, shape->name, "a function cannot return a function, only a pointer to one");
    if (node->dim_count > 0) syntaxErrorAt(p, shape->name, "a function cannot return an array");
    node->is_const = 0;
    addChildClike(p->program, node);
    if (check(p, CLIKE_TOKEN_SEMICOLON) || check(p, CLIKE_TOKEN_COMMA)) return false;
    if (!check(p, CLIKE_TOKEN_LBRACE)) {
        expected(p, "'{' or ';'");
        return false;
    }
    if (p->function.length > 0) {
        syntaxErrorAt(p, p->current, "a function cannot stand inside another one");
        return false;
    }
    int names = knownNameCount;
    for (int i = 0; i < list->child_count; i++) {
        ASTNodeClike *param = list->children[i];
        if (param->token.length == 0) syntaxErrorAt(p, param->left->token, "parameter %d has no name", i + 1);
        noteName(p, &param->token);
    }
    p->function = shape->name;
    p->uses_goto = false;
    setRightClike(node, block(p));
    node->uses_goto = p->uses_goto;
    p->function.length = 0;
    forgetNamesFrom(names);
    settleWords(p);
    return true;
}

void initParserClike(ParserClike *parser, const char *source, const char *path) {
    memset(parser, 0, sizeof(*parser));
    parser->path = path;
    clikeInitLexer(&parser->lexer, source);
    parser->current = clikeNextToken(&parser->lexer);
    parser->next = clikeNextToken(&parser->lexer);
}

void freeParserClike(ParserClike *parser) {
    (void)parser; // It holds nothing of its own
}

ASTNodeClike* parseProgramClike(ParserClike *p) {
    p->program = p->into = newASTNodeClike(TCAST_PROGRAM, p->current);
    ClikeToken deep;
    clikeForgetTooDeep();
    while (!check(p, CLIKE_TOKEN_EOF)) {
        if (check(p, CLIKE_TOKEN_IMPORT)) {
            bool directive = p->current.lexeme[0] == '#'; // `#import "x"` needs no ';'
            advanceParser(p);
            ASTNodeClike *path = stringNode(p);
            path->type = TCAST_IMPORT;
            addChildClike(p->program, path);
            bool ended = directive ? !p->failed : check(p, CLIKE_TOKEN_SEMICOLON);
            if (clikeTooDeep(p->program, &deep)) syntaxErrorAt(p, deep, PSCAL_NESTED_TOO_DEEPLY);
            // Now, so that the types it names are known in what follows, the token after the ';' included
            else if (ended) clikeLoadImport(path, p->path);
            if (!directive || check(p, CLIKE_TOKEN_SEMICOLON)) expectToken(p, CLIKE_TOKEN_SEMICOLON);
        } else if (check(p, CLIKE_TOKEN_SEMICOLON)) {
            advanceParser(p);
        } else if (startsDeclaration(p)) {
            if (!declaration(p, p->program)) expectToken(p, CLIKE_TOKEN_SEMICOLON);
        } else if (check(p, CLIKE_TOKEN_IDENTIFIER) && p->next.type == CLIKE_TOKEN_LPAREN) {
            syntaxErrorAt(p, p->current, "'%.*s' needs a type in front of it", p->current.length, p->current.lexeme);
        } else {
            expected(p, "a declaration or a function");
        }
    }
    if (clikeTooDeep(p->program, &deep)) syntaxErrorAt(p, deep, PSCAL_NESTED_TOO_DEEPLY);
    return p->program;
}
