#include "clike/semantics.h"
#include "core/globals.h"
#include "core/utils.h"
#include "clike/errors.h"
#include "clike/builtins.h"
#include "clike/library.h"
#include "clike/parser.h"
#include "clike/preproc.h"
#include "ast/ast.h"
#include "common/name_index.h"
#include "common/stack_guard.h"
#include "backend_ast/builtin.h"
#include <pscal_paths.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include "common/path_virtualization.h"

// ---- What builtins return ----

static int builtinMatches(const char *name, const char *const *candidates, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (strcasecmp(name, candidates[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static VarType builtinReturnType(const char* name) {
    if (!name) return TYPE_VOID;

    static const char *const charFuncs[] = {
        "chr", "readkey", "upcase", "toupper", "char", "tochar"
    };
    if (builtinMatches(name, charFuncs, sizeof(charFuncs) / sizeof(charFuncs[0]))) {
        return TYPE_CHAR;
    }

    static const char *const booleanFuncs[] = {
        "bool", "tobool", "keypressed", "issoundplaying", "quitrequested",
        "eof", "mstreamloadfromfile", "fileexists", "channelisclosed"
    };
    if (builtinMatches(name, booleanFuncs, sizeof(booleanFuncs) / sizeof(booleanFuncs[0]))) {
        return TYPE_BOOLEAN;
    }

    static const char *const stringFuncs[] = {
        "inttostr", "realtostr", "formatfloat", "paramstr", "copy", "getenv", "dosgetenv",
        "findfirst", "findnext", "dosfindfirst", "dosfindnext", "mstreambuffer",
        "dnslookup", "apireceive", "jsonget", "httpgetheader", "socketpeeraddr", "trim",
        "httpgetlastheaders", "httplasterror", "strinsert", "strdelete"
    };
    if (builtinMatches(name, stringFuncs, sizeof(stringFuncs) / sizeof(stringFuncs[0]))) {
        return TYPE_UNICODE_STRING;
    }

    static const char *const memoryStreamFuncs[] = {
        "apisend", "socketreceive", "mstreamcreate", "mstreamfromstring"
    };
    if (builtinMatches(name, memoryStreamFuncs, sizeof(memoryStreamFuncs) / sizeof(memoryStreamFuncs[0]))) {
        return TYPE_MEMORYSTREAM;
    }

    static const char *const pointerFuncs[] = { "newobj" };
    if (builtinMatches(name, pointerFuncs, sizeof(pointerFuncs) / sizeof(pointerFuncs[0]))) {
        return TYPE_POINTER;
    }

    static const char *const fileFuncs[] = { "fopen" };
    if (builtinMatches(name, fileFuncs, sizeof(fileFuncs) / sizeof(fileFuncs[0]))) {
        return TYPE_FILE;
    }

    static const char *const byteFuncs[] = { "byte", "tobyte" };
    if (builtinMatches(name, byteFuncs, sizeof(byteFuncs) / sizeof(byteFuncs[0]))) {
        return TYPE_BYTE;
    }

    static const char *const floatFuncs[] = { "float", "tofloat" };
    if (builtinMatches(name, floatFuncs, sizeof(floatFuncs) / sizeof(floatFuncs[0]))) {
        return TYPE_FLOAT;
    }

    static const char *const doubleFuncs[] = {
        "cos", "sin", "tan", "ln", "exp", "real", "cosh", "sinh", "tanh",
        "cotan", "arccos", "arcsin", "arctan", "atan2", "double", "todouble",
        "realtimeclock", "sqrt"
    };
    if (builtinMatches(name, doubleFuncs, sizeof(doubleFuncs) / sizeof(doubleFuncs[0]))) {
        return TYPE_DOUBLE;
    }

    static const char *const longDoubleFuncs[] = { "chudnovsky" };
    if (builtinMatches(name, longDoubleFuncs, sizeof(longDoubleFuncs) / sizeof(longDoubleFuncs[0]))) {
        return TYPE_LONG_DOUBLE;
    }

    static const char *const int64Funcs[] = { "paramcount" };
    if (builtinMatches(name, int64Funcs, sizeof(int64Funcs) / sizeof(int64Funcs[0]))) {
        /* Return a wide integer to match the builtin implementation. */
        return TYPE_INT64;
    }

    // FileSize returns the current size of a file as an int64.
    if (strcasecmp(name, "filesize") == 0) {
        return TYPE_INT64;
    }

    return TYPE_VOID;
}

// The functions CLike names itself, or whose result the tables above and the core's don't have.
static const struct { const char *name; VarType type; } kFunctionResults[] = {
    {"printf", TYPE_INT32},
    {"fprintf", TYPE_INT32},
    {"scanf", TYPE_INT32},
    {"strlen", TYPE_INT32},
    {"strcmp", TYPE_INT32},
    {"strcasecmp", TYPE_INT32},
    {"strerror", TYPE_UNICODE_STRING},
    {"itoa", TYPE_VOID},
    {"exit", TYPE_VOID},
    {"mstreamsavetofile", TYPE_VOID},
    {"mstreamfree", TYPE_VOID},
    {"mstreamappendbyte", TYPE_VOID},
    {"hasextbuiltin", TYPE_INT32},
    {"extbuiltincategorycount", TYPE_INT32},
    {"extbuiltincategoryname", TYPE_UNICODE_STRING},
    {"extbuiltinfunctioncount", TYPE_INT32},
    {"extbuiltinfunctionname", TYPE_UNICODE_STRING},
    {"extbuiltingroupcount", TYPE_INT32},
    {"extbuiltingroupname", TYPE_UNICODE_STRING},
    {"extbuiltingroupfunctioncount", TYPE_INT32},
    {"extbuiltingroupfunctionname", TYPE_UNICODE_STRING},
    {"mutex", TYPE_INT32},
    {"rcmutex", TYPE_INT32},
    {"lock", TYPE_VOID},
    {"unlock", TYPE_VOID},
    {"destroy", TYPE_VOID},
    {"destroymutex", TYPE_VOID},
    {"httpsession", TYPE_INT32},
    {"httpclose", TYPE_VOID},
    {"httpsetheader", TYPE_VOID},
    {"httpclearheaders", TYPE_VOID},
    {"httpsetoption", TYPE_VOID},
    {"httperrorcode", TYPE_INT32},
    {"httprequest", TYPE_INT32},
    {"httprequesttofile", TYPE_INT32},
    {"httprequestasync", TYPE_TASK},
    {"httprequestasynctofile", TYPE_TASK},
    {"httptryawait", TYPE_INT32},
    {"httpisdone", TYPE_INT32},
    {"taskspawn", TYPE_TASK},
    {"taskawait", TYPE_INT32},
    {"taskdone", TYPE_INT32},
    {"taskcancel", TYPE_INT32},
    {"channelcreate", TYPE_CHANNEL},
    {"getpid", TYPE_INT32},
    {"trunc", TYPE_INT64},
    {"round", TYPE_INT64},
    {"floor", TYPE_INT64},
    {"ceil", TYPE_INT64},
    {"power", TYPE_DOUBLE},
    {"log10", TYPE_DOUBLE},
    {"malloc", TYPE_POINTER},
    {"calloc", TYPE_POINTER},
    {"realloc", TYPE_POINTER},
    {"free", TYPE_VOID},
    {"memcpy", TYPE_POINTER},
    {"memmove", TYPE_POINTER},
    {"memset", TYPE_POINTER},
    {"memcmp", TYPE_INT32},
    {"fread", TYPE_INT64},
    {"fwrite", TYPE_INT64},
    {"sprintf", TYPE_INT32},
    {"snprintf", TYPE_INT32},
    {"sscanf", TYPE_INT32},
    {"fscanf", TYPE_INT32},
    {"__cl_free", TYPE_VOID},
    {"__cl_permute", TYPE_VOID},
};

// The arguments of the builtins whose calls are checked here: i a whole number, s text, S text or a
// whole number, t a task, m an mstream, p a pointer, P a pointer, an array or text, f a file, B text, an
// mstream or NULL, * anything; a + at the end stands for any more.
static const struct { const char *name; const char *args; const char *expects; } kArguments[] = {
    {"mutex", "", "no arguments"},
    {"rcmutex", "", "no arguments"},
    {"realtimeclock", "", "no arguments"},
    {"httpsession", "", "no arguments"},
    {"mstreamcreate", "", "no arguments"},
    {"lock", "i", "(mutex:int)"},
    {"unlock", "i", "(mutex:int)"},
    {"destroy", "i", "(mutex:int)"},
    {"destroymutex", "i", "(mutex:int)"},
    {"httpclose", "i", "(session:int)"},
    {"httpclearheaders", "i", "(session:int)"},
    {"httpgetlastheaders", "i", "(session:int)"},
    {"httperrorcode", "i", "(session:int)"},
    {"httplasterror", "i", "(session:int)"},
    {"httpsetheader", "iss", "(session:int, name:string, value:string)"},
    {"httpsetoption", "isS", "(session:int, key:string, value:int|string)"},
    {"httpgetheader", "is", "(session:int, name:string)"},
    {"httprequesttofile", "issBs", "(session:int, method:string, url:string, body:string|mstream|NULL, out:string)"},
    {"httprequestasync", "****", "4 arguments"},
    {"httprequestasynctofile", "*****", "5 arguments"},
    {"httptryawait", "t*", "(id:task, out:mstream)"},
    {"httpisdone", "t", "(id:task)"},
    {"taskawait", "t", "(task)"},
    {"taskdone", "t", "(task)"},
    {"taskcancel", "t", "(task)"},
    {"channelcreate", "*", "1 argument"},
    {"mstreamloadfromfile", "ps", "(stream:&mstream, path:string)"},
    {"mstreamsavetofile", "ps", "(stream:&mstream, path:string)"},
    {"mstreamfree", "p", "(stream:&mstream)"},
    {"mstreambuffer", "m", "(stream:mstream)"},
    {"malloc", "i", "(size)"},
    {"calloc", "ii", "(count, size)"},
    {"realloc", "pi", "(pointer, size)"},
    {"free", "p", "(pointer)"},
    {"memcpy", "PPi", "(to, from, size)"},
    {"memmove", "PPi", "(to, from, size)"},
    {"memset", "Pii", "(block, byte, size)"},
    {"memcmp", "PPi", "(block, block, size)"},
    {"fread", "Piif", "(block, size, count, FILE *)"},
    {"fwrite", "Piif", "(block, size, count, FILE *)"},
    {"sprintf", "Ps+", "(char *, format, ...)"},
    {"snprintf", "Pis+", "(char *, size, format, ...)"},
    {"sscanf", "ss+", "(text, format, ...)"},
    {"fscanf", "fs+", "(FILE *, format, ...)"},
};

// ---- Types ----

static bool isPlain(const ClikeType *t) {
    return !t->pointer && !t->whole && t->dims == 0;
}

static bool isIntBase(VarType t) {
    return isIntlikeType(t) || t == TYPE_CHAR || t == TYPE_BOOLEAN;
}

bool clikeIsInt(const ClikeType *t) {
    return isPlain(t) && !t->function && isIntBase(t->base);
}

bool clikeIsReal(const ClikeType *t) {
    return isPlain(t) && isRealType(t->base);
}

bool clikeIsText(const ClikeType *t) {
    return isPlain(t) && isPascalStringType(t->base);
}

bool clikeIsPointer(const ClikeType *t) {
    return t->whole || (t->pointer && t->dims == 0);
}

static bool isArrayType(const ClikeType *t) {
    return t->dims > 0 && !t->whole;
}

bool clikeIsCharPointer(const ClikeType *t) {
    return t->pointer && t->more == 0 && !t->whole && t->dims == 0 && t->base == TYPE_CHAR;
}

bool clikeIsCharArray(const ClikeType *t) {
    return !t->pointer && t->dims == 1 && t->base == TYPE_CHAR; // or a pointer to a whole one
}

bool clikeIsVoidPointer(const ClikeType *t) {
    return t->pointer && t->more == 0 && !t->whole && t->dims == 0 && t->base == TYPE_VOID;
}

static bool isFile(const ClikeType *t) {
    return isPlain(t) && t->base == TYPE_FILE;
}

static bool isUnknown(const ClikeType *t) {
    return t->base == TYPE_UNKNOWN;
}

static bool isVoid(const ClikeType *t) {
    return isPlain(t) && t->base == TYPE_VOID;
}

static bool isRecord(const ClikeType *t) {
    return isPlain(t) && t->base == TYPE_RECORD;
}

static bool isNumber(const ClikeType *t) {
    return clikeIsInt(t) || clikeIsReal(t);
}

bool clikeIsNull(const ASTNodeClike *n) {
    return n && n->type == TCAST_NUMBER && n->token.int_val == 0 &&
           (clikeIsPointer(&n->ctype) || (clikeIsInt(&n->ctype) && n->token.type == CLIKE_TOKEN_NUMBER));
}

// "x" where a character is wanted.
static bool isOneCharText(const ASTNodeClike *n) {
    return n->type == TCAST_STRING && n->token.length == 1;
}

VarType clikePromotedType(VarType t) {
    switch (t) {
        case TYPE_CHAR:
        case TYPE_BOOLEAN:
        case TYPE_BYTE:
        case TYPE_WORD:
        case TYPE_INT8:
        case TYPE_UINT8:
        case TYPE_INT16:
        case TYPE_UINT16:
            return TYPE_INT32;
        default:
            return t;
    }
}

static int numberRank(VarType t) {
    switch (t) {
        case TYPE_LONG_DOUBLE: return 7;
        case TYPE_DOUBLE: return 6;
        case TYPE_FLOAT: return 5;
        case TYPE_UINT64: return 4;
        case TYPE_INT64: return 3;
        case TYPE_UINT32: return 2;
        default: return 1;
    }
}

VarType clikeCommonType(VarType a, VarType b) {
    a = clikePromotedType(a);
    b = clikePromotedType(b);
    return numberRank(a) >= numberRank(b) ? a : b;
}

long long clikeWrapToType(long long v, VarType t) {
    switch (t) {
        case TYPE_CHAR:
        case TYPE_BYTE:
        case TYPE_UINT8: return (uint8_t)v;
        case TYPE_INT8: return (int8_t)v;
        case TYPE_WORD:
        case TYPE_UINT16: return (uint16_t)v;
        case TYPE_INT16: return (int16_t)v;
        case TYPE_INT32: return (int32_t)v;
        case TYPE_UINT32: return (uint32_t)v;
        case TYPE_BOOLEAN: return v != 0;
        default: return v;
    }
}

static long long scalarSize(VarType t) {
    switch (t) {
        case TYPE_BOOLEAN:
        case TYPE_CHAR:
        case TYPE_INT8:
        case TYPE_UINT8:
        case TYPE_BYTE: return 1;
        case TYPE_INT16:
        case TYPE_UINT16:
        case TYPE_WORD: return 2;
        case TYPE_INT32:
        case TYPE_UINT32:
        case TYPE_FLOAT: return 4;
        case TYPE_LONG_DOUBLE: return (long long)sizeof(long double);
        case TYPE_VOID:
        case TYPE_UNKNOWN: return 0;
        default: return 8;
    }
}

static long long typeAlignment(const ClikeType *t);

// The bytes C gives a value of this type; 0 when that isn't known here.
static long long typeSize(const ClikeType *t) {
    if (t->whole) return 8;
    if (t->record && t->record->levels > PSCAL_MAX_RECORD_EMBED_DEPTH) return 0; // Reported by checkStruct
    long long size = t->pointer ? 8 : 0;
    if (!t->pointer && t->base == TYPE_RECORD) {
        const ASTNodeClike *decl = t->record ? t->record->decl : NULL;
        long long most = 1;
        for (int i = 0; decl && i < decl->child_count; i++) {
            const ClikeType *field = &decl->children[i]->ctype;
            long long alignment = typeAlignment(field), bytes = typeSize(field);
            if (alignment > most) most = alignment;
            if (!t->record->is_union) size = (size + alignment - 1) / alignment * alignment + bytes;
            else if (bytes > size) size = bytes;
        }
        size = (size + most - 1) / most * most;
    } else if (!t->pointer) {
        size = scalarSize(t->base);
    }
    for (int i = 0; i < t->dims; i++) size *= t->dim[i];
    return size;
}

long long clikeSizeOf(const ClikeType *t) {
    return typeSize(t);
}

static long long typeAlignment(const ClikeType *t) {
    if (t->whole || t->pointer) return 8;
    if (t->record && t->record->levels > PSCAL_MAX_RECORD_EMBED_DEPTH) return 1; // Reported by checkStruct
    if (t->base != TYPE_RECORD) return scalarSize(t->base) > 0 ? scalarSize(t->base) : 1;
    long long most = 1;
    const ASTNodeClike *decl = t->record ? t->record->decl : NULL;
    for (int i = 0; decl && i < decl->child_count; i++) {
        long long alignment = typeAlignment(&decl->children[i]->ctype);
        if (alignment > most) most = alignment;
    }
    return most;
}

// ---- State of a check ----

typedef struct {
    ASTNodeClike *decl;  // NULL for stdin, stdout and stderr
    const char *name;
    int length;
} Binding;

typedef struct {
    ASTNodeClike *decl;  // The definition once there is one, else the first prototype
    bool called;
} Function;

typedef struct {
    const char *name;
    int length;
    int tag;
} Spelling;

typedef struct {
    char *path;          // NULL: a part of C's library that the program uses (library.c)
    char *source;
    ASTNodeClike *tree;
} Module;

#define TABLE(type) struct { type *items; int count; int capacity; }

static PSCAL_THREAD_LOCAL TABLE(Binding) bindings;
static PSCAL_THREAD_LOCAL NameIndex bindingNames; // Of bindings
static PSCAL_THREAD_LOCAL TABLE(Function) functions;
static PSCAL_THREAD_LOCAL NameIndex functionNames; // Where each stands in it
static PSCAL_THREAD_LOCAL TABLE(Spelling) spellings;
static PSCAL_THREAD_LOCAL TABLE(Module) modules;
static PSCAL_THREAD_LOCAL TABLE(char *) importsSeen;
static PSCAL_THREAD_LOCAL TABLE(ASTNodeClike *) statics; // The functions' variables that live as long as the program
static PSCAL_THREAD_LOCAL TABLE(ASTNodeClike *) labels;  // Of the function being checked
static PSCAL_THREAD_LOCAL long long lastEnumValue = 0;
static PSCAL_THREAD_LOCAL int madeNames = 0;        // Numbers for statics and for the variables behind (type){...}
static PSCAL_THREAD_LOCAL bool allocates = false;   // The program calls malloc or one like it
static PSCAL_THREAD_LOCAL bool startsWithArguments = false;
static PSCAL_THREAD_LOCAL int scopeStart = 0;       // Where the innermost scope's bindings begin
static PSCAL_THREAD_LOCAL int loopDepth = 0;
static PSCAL_THREAD_LOCAL int breakDepth = 0;       // Loops and switches
static PSCAL_THREAD_LOCAL int hoistedCount = 0;
static PSCAL_THREAD_LOCAL bool inSwitch = false;    // Checking the direct statements of a switch
static PSCAL_THREAD_LOCAL ASTNodeClike *currentFunction = NULL;

static void *growTable(void *items, int count, int *capacity, size_t size) {
    if (count < *capacity) return items;
    int more = *capacity ? *capacity * 2 : 16;
    void *grown = realloc(items, (size_t)more * size);
    if (!grown) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
    *capacity = more;
    return grown;
}

#define PUSH(table, ...) \
    do { \
        (table).items = growTable((table).items, (table).count, &(table).capacity, sizeof((table).items[0])); \
        (table).items[(table).count++] = (__VA_ARGS__); \
    } while (0)

static void problem(const char *kind, const ClikeToken *at, const char *format, ...) {
    fprintf(stderr, "%s error: ", kind);
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fprintf(stderr, " at %s\n", pscalPlaceName(at->line, at->column));
    clike_error_count++;
}

// Asked by the functions that a program's nesting goes through; reported once.
static bool tooDeep(const ClikeToken *at) {
    static PSCAL_THREAD_LOCAL int reported_as = 0; // clike_error_count after the report
    if (!pscalStackLow()) return false;
    if (!reported_as || clike_error_count < reported_as) {
        problem("Type", at, PSCAL_NESTED_TOO_DEEPLY);
        reported_as = clike_error_count;
    }
    return true;
}

// A type's name in a message: the VM's name for a plain value, C's for the rest.
static const char *label(const ClikeType *t, char *buffer, size_t size) {
    if (isPlain(t) && t->base != TYPE_RECORD && !t->function) {
        snprintf(buffer, size, "%s", varTypeToString(t->base));
        return buffer;
    }
    return clikeTypeName(t, buffer, size);
}

static bool sameName(const ClikeToken *token, const char *name, int length) {
    return token->length == length && strncmp(token->lexeme, name, (size_t)length) == 0;
}

static bool sameNameAnyCase(const ClikeToken *token, const char *name, int length) {
    return token->length == length && strncasecmp(token->lexeme, name, (size_t)length) == 0;
}

static Function *findFunction(const ClikeToken *name) {
    for (int i = nameIndexNewest(&functionNames, name->lexeme, (size_t)name->length); i >= 0;
         i = nameIndexOlder(&functionNames, i)) {
        const ClikeToken *known = &functions.items[i].decl->token;
        if (sameNameAnyCase(name, known->lexeme, known->length)) return &functions.items[i];
    }
    return NULL;
}

static void tokenName(const ClikeToken *token, char *buffer, size_t size) {
    snprintf(buffer, size, "%.*s", token->length, token->lexeme);
}

static bool isBuiltinName(const ClikeToken *token) {
    char name[128];
    tokenName(token, name, sizeof(name));
    return clikeGetBuiltinID(name) != -1;
}

/* The VM looks names up without regard to case, and has names of its own that C doesn't know. A
 * variable whose name would mean something else there gets a number, and the translator writes it as
 * name__c<number>. */
static int nameTag(const ClikeToken *token) {
    static const char *const kVmWords[] = {"result", "myself", "my", "self", "nil", "true", "false", "null"};
    int same = 0;
    for (int i = 0; i < spellings.count; i++) {
        Spelling *s = &spellings.items[i];
        if (!sameNameAnyCase(token, s->name, s->length)) continue;
        if (sameName(token, s->name, s->length)) return s->tag;
        same++;
    }
    int tag = same > 0 ? same + 1 : 0;
    for (size_t i = 0; tag == 0 && i < sizeof(kVmWords) / sizeof(kVmWords[0]); i++) {
        if (sameNameAnyCase(token, kVmWords[i], (int)strlen(kVmWords[i]))) tag = 1;
    }
    if (tag == 0 && (findFunction(token) || isBuiltinName(token))) tag = 1;
    PUSH(spellings, (Spelling){token->lexeme, token->length, tag});
    return tag;
}

static void bindName(ASTNodeClike *decl, const char *name, int length) {
    nameIndexCut(&bindingNames, bindings.count);
    PUSH(bindings, (Binding){decl, name, length});
    if (!nameIndexAdd(&bindingNames, name, (size_t)length)) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
}

// The newest binding that may have the name; nameIndexOlder gives the others.
static int newestBinding(const char *name, int length) {
    nameIndexCut(&bindingNames, bindings.count);
    return nameIndexNewest(&bindingNames, name, (size_t)length);
}

static int openScope(void) {
    int outer = scopeStart;
    scopeStart = bindings.count;
    return outer;
}

static void closeScope(int outer) {
    bindings.count = scopeStart;
    scopeStart = outer;
}

static void declare(ASTNodeClike *decl) {
    const ClikeToken *name = &decl->token;
    for (int i = newestBinding(name->lexeme, name->length); i >= scopeStart; i = nameIndexOlder(&bindingNames, i)) {
        if (sameName(name, bindings.items[i].name, bindings.items[i].length)) {
            problem("Scope", name, "duplicate %s '%.*s'", decl->type == TCAST_PARAM ? "parameter" : "declaration",
                    name->length, name->lexeme);
            return;
        }
    }
    if (decl->is_static) decl->name_tag = 2000000 + madeNames++;
    else decl->name_tag = inSwitch || decl->hoisted ? 1000 + hoistedCount++ : nameTag(name);
    bindName(decl, name->lexeme, name->length);
}

// The variable whose first value is being checked. That value can take its size and its address, but where it reads
// a variable of the same name, that is an outer one: C's `int x = x;` would read the new x, which has no value yet.
static PSCAL_THREAD_LOCAL const ASTNodeClike *startingVariable = NULL;
static PSCAL_THREAD_LOCAL bool seesStarting = false;

static Binding *lookUp(const ClikeToken *name) {
    for (int i = newestBinding(name->lexeme, name->length); i >= 0; i = nameIndexOlder(&bindingNames, i)) {
        if (startingVariable && bindings.items[i].decl == startingVariable && !seesStarting) continue;
        if (sameName(name, bindings.items[i].name, bindings.items[i].length)) return &bindings.items[i];
    }
    return NULL;
}

// ---- Constant values ----

bool clikeConstValue(const ASTNodeClike *n, long long *out) {
    if (!n || clikeNoRoomFor(n)) return false;
    if (n->has_value) {
        *out = n->value;
        return true;
    }
    long long a, b;
    VarType type = n->ctype.base;
    switch (n->type) {
        case TCAST_NUMBER:
            if (!clikeIsInt(&n->ctype)) return false;
            *out = n->token.int_val;
            return true;
        case TCAST_IDENTIFIER:
            if (!n->decl || !n->decl->has_value) return false;
            *out = n->decl->value;
            return true;
        case TCAST_CAST:
            if (!clikeIsInt(&n->ctype) || !clikeConstValue(n->left, &a)) return false;
            *out = clikeWrapToType(a, type);
            return true;
        case TCAST_UNOP:
            if (!clikeIsInt(&n->ctype) || !clikeConstValue(n->left, &a)) return false;
            switch (n->token.type) {
                case CLIKE_TOKEN_MINUS: a = (long long)(0ULL - (unsigned long long)a); break;
                case CLIKE_TOKEN_TILDE: a = ~a; break;
                case CLIKE_TOKEN_BANG: a = !a; break;
                default: break;
            }
            *out = clikeWrapToType(a, type);
            return true;
        case TCAST_TERNARY:
            if (!clikeIsInt(&n->ctype) || !clikeConstValue(n->left, &a)) return false;
            if (!clikeConstValue(a ? n->right : n->third, &b)) return false;
            *out = clikeWrapToType(b, type);
            return true;
        case TCAST_BINOP: {
            if (!clikeIsInt(&n->ctype) || !clikeConstValue(n->left, &a)) return false;
            if (n->token.type == CLIKE_TOKEN_AND_AND && !a) { *out = 0; return true; }
            if (n->token.type == CLIKE_TOKEN_OR_OR && a) { *out = 1; return true; }
            if (!clikeConstValue(n->right, &b)) return false;
            ClikeTokenType op = n->token.type;
            VarType common = clikeCommonType(n->left->ctype.base, n->right->ctype.base);
            bool is_unsigned = common == TYPE_UINT64;
            if (op != CLIKE_TOKEN_SHL && op != CLIKE_TOKEN_SHR && op != CLIKE_TOKEN_AND_AND && op != CLIKE_TOKEN_OR_OR) {
                a = clikeWrapToType(a, common);
                b = clikeWrapToType(b, common);
            }
            unsigned long long ua = (unsigned long long)a, ub = (unsigned long long)b;
            long long r;
            switch (op) {
                case CLIKE_TOKEN_PLUS: r = (long long)(ua + ub); break;
                case CLIKE_TOKEN_MINUS: r = (long long)(ua - ub); break;
                case CLIKE_TOKEN_STAR: r = (long long)(ua * ub); break;
                case CLIKE_TOKEN_SLASH:
                    if (b == 0 || (a == LLONG_MIN && b == -1)) return false;
                    r = is_unsigned ? (long long)(ua / ub) : a / b;
                    break;
                case CLIKE_TOKEN_PERCENT:
                    if (b == 0 || (a == LLONG_MIN && b == -1)) return false;
                    r = is_unsigned ? (long long)(ua % ub) : a % b;
                    break;
                case CLIKE_TOKEN_BIT_AND: r = a & b; break;
                case CLIKE_TOKEN_BIT_OR: r = a | b; break;
                case CLIKE_TOKEN_BIT_XOR: r = a ^ b; break;
                case CLIKE_TOKEN_SHL:
                    if (b < 0 || b > 63) return false;
                    r = (long long)(ua << b);
                    break;
                case CLIKE_TOKEN_SHR:
                    if (b < 0 || b > 63) return false;
                    r = n->left->ctype.base == TYPE_UINT64 ? (long long)(ua >> b) : a >> b;
                    break;
                case CLIKE_TOKEN_EQUAL_EQUAL: r = a == b; break;
                case CLIKE_TOKEN_BANG_EQUAL: r = a != b; break;
                case CLIKE_TOKEN_LESS: r = is_unsigned ? ua < ub : a < b; break;
                case CLIKE_TOKEN_LESS_EQUAL: r = is_unsigned ? ua <= ub : a <= b; break;
                case CLIKE_TOKEN_GREATER: r = is_unsigned ? ua > ub : a > b; break;
                case CLIKE_TOKEN_GREATER_EQUAL: r = is_unsigned ? ua >= ub : a >= b; break;
                case CLIKE_TOKEN_AND_AND:
                case CLIKE_TOKEN_OR_OR: r = b != 0; break;
                default: return false;
            }
            // What doesn't fit an int is computed in 64 bits, as the VM computes it.
            if (type == TYPE_INT32 && r != (int32_t)r) return false;
            *out = clikeWrapToType(r, type);
            return true;
        }
        default:
            return false;
    }
}

// ---- Expressions ----

static ClikeType check(ASTNodeClike *n);

static ClikeType unknownType(void) {
    return clikeScalar(TYPE_UNKNOWN);
}

static ASTNodeClike *zeroNode(ClikeToken at) {
    at.type = CLIKE_TOKEN_NUMBER;
    at.lexeme = "0";
    at.length = 1;
    at.int_val = 0;
    ASTNodeClike *zero = newASTNodeClike(TCAST_NUMBER, at);
    clikeSetType(zero, clikeScalar(TYPE_INT32));
    return zero;
}

static ClikeType decayed(const ClikeType *t);

static bool pointerFits(const ClikeType *to, const ASTNodeClike *value) {
    const ClikeType *from = &value->ctype;
    if (clikeIsNull(value)) return true;
    if (clikeIsText(from)) return clikeIsCharPointer(to) || clikeIsVoidPointer(to);
    if (clikeIsFunctionPointer(from)) return clikeIsVoidPointer(to);
    if (!clikeIsPointer(from) && !isArrayType(from)) return false;
    if (clikeIsVoidPointer(to) || clikeIsVoidPointer(from)) return true;
    if (to->base != from->base || to->record != from->record || to->function != from->function) return false;
    if (to->whole) {
        // A parameter `int m[][4]`, or p = &m for the same kind of p
        if (from->dims != to->dims || to->pointer != from->pointer || to->more != from->more) return false;
        for (int i = 1; i < to->dims; i++) {
            if (to->dim[i] != from->dim[i]) return false;
        }
        return true;
    }
    if (from->dims > 1) return false;
    ClikeType first = *from; // int *p = &array is taken as int *p = array
    first.whole = false;
    first = decayed(&first);
    return first.more == to->more;
}

// Whether a value can become the pointer to a function `to`.
static bool functionFits(const ClikeType *to, const ASTNodeClike *value) {
    const ClikeType *from = &value->ctype;
    if (clikeIsNull(value) || clikeIsVoidPointer(from)) return true;
    if (clikeIsInt(from)) return value->type != TCAST_NUMBER; // An int can hold a function's address
    if (!clikeIsFunctionPointer(from)) return false;
    if (from->function == to->function) return true;
    return (from->function->open || to->function->open) && clikeSameType(&from->function->result, &to->function->result);
}

// Whether C (or CLike, which adds str and whole arrays) converts the value to that type by itself.
// `through`: the target is a field or behind a pointer, where CLike also cuts a real to a whole number.
static bool fits(const ClikeType *to, const ASTNodeClike *value, bool through) {
    const ClikeType *from = &value->ctype;
    if (isUnknown(to) || isUnknown(from)) return true;
    if (isVoid(to) || isVoid(from)) return false;
    if (isArrayType(to)) return to->dim[0] > 0 && clikeSameType(to, from);
    if (clikeIsPointer(to)) return pointerFits(to, value);
    if (clikeIsFunctionPointer(to)) return functionFits(to, value);
    if (isFile(to) && clikeIsNull(value)) return true;
    if (to->base == TYPE_BOOLEAN) return isNumber(from) || clikeIsPointer(from) || clikeIsFunctionPointer(from);
    if (isRecord(to)) return isRecord(from) && from->record == to->record;
    if (clikeIsText(to)) {
        return clikeIsText(from) || clikeIsInt(from) || clikeIsCharPointer(from) || clikeIsCharArray(from);
    }
    if (clikeIsInt(to)) {
        // An int can hold a function's address
        return clikeIsInt(from) || isOneCharText(value) || clikeIsVoidPointer(from) || clikeIsFunctionPointer(from) ||
               (through && clikeIsReal(from));
    }
    if (clikeIsReal(to)) return isNumber(from);
    return isPlain(from) && from->base == to->base;
}

static void checkCondition(ASTNodeClike *n) {
    if (!n) return;
    ClikeType t = check(n);
    if (isUnknown(&t) || isNumber(&t) || clikeIsPointer(&t) || isArrayType(&t) || clikeIsFunctionPointer(&t) ||
        isFile(&t)) return;
    char name[96];
    problem("Type", &n->token, clikeIsText(&t) ? "a %s is not a condition; compare it, for example with \"\"" : "a %s is not a condition",
            label(&t, name, sizeof(name)));
}

// More indexes than the array has dimensions: names[i][j] with `char *names[3]` is (names[i])[j].
static void splitAccess(ASTNodeClike *n, int first) {
    ASTNodeClike *inner = newASTNodeClike(TCAST_ARRAY_ACCESS, n->token);
    setLeftClike(inner, n->left);
    for (int i = 0; i < first; i++) addChildClike(inner, n->children[i]);
    for (int i = first; i < n->child_count; i++) n->children[i - first] = n->children[i];
    n->child_count -= first;
    setLeftClike(n, inner);
}

static ClikeType elementOf(const ClikeType *t, int indexes) {
    ClikeType element = *t;
    if (t->dims > 0) {
        element.whole = false;
        element.dims = t->dims - indexes;
        for (int i = 0; i < element.dims; i++) element.dim[i] = t->dim[i + indexes];
        for (int i = element.dims; i < CLIKE_MAX_DIMS; i++) element.dim[i] = 0;
    } else if (t->more > 0) {
        element.more--;
        element.const_target = element.more == 0 && t->const_base;
    } else {
        element.pointer = false;
        element.const_target = false;
    }
    return element;
}

static ClikeType checkAccess(ASTNodeClike *n) {
    // (*p)[i] with `int *p = &array` is p[i]
    if (n->left->type == TCAST_DEREF) {
        bool sum = n->left->left->type == TCAST_BINOP;
        ClikeType target = check(n->left->left);
        if (sum && n->left->left->type == TCAST_ARRAY_ACCESS) { // (*(table + i))[j] is table[i][j]
            ASTNodeClike *deref = n->left;
            setLeftClike(n, deref->left);
            deref->left = NULL;
            freeASTClike(deref);
        } else if (target.pointer && target.more == 0 && !target.whole && target.dims == 0 && target.base != TYPE_VOID) {
            if (n->child_count == 1) {
                ASTNodeClike *deref = n->left;
                setLeftClike(n, deref->left);
                deref->left = NULL;
                freeASTClike(deref);
            } else {
                // p = &matrix: only the VM knows the dimensions
                clikeSetType(n->left, elementOf(&target, 1));
                for (int i = 0; i < n->child_count; i++) check(n->children[i]);
                return elementOf(&target, 1);
            }
        }
    }
    ClikeType base = check(n->left);
    for (int i = 0; i < n->child_count; i++) {
        ClikeType index = check(n->children[i]);
        if (!isUnknown(&index) && !clikeIsInt(&index)) {
            problem("Type", &n->children[i]->token, "array index must be integer");
        }
    }
    if (isUnknown(&base)) return base;
    int usable = base.dims > 0 ? base.dims : 1;
    if (n->child_count > usable) {
        splitAccess(n, usable);
        return check(n);
    }
    if (clikeIsText(&base)) return clikeScalar(TYPE_CHAR);
    if (base.dims == 0 && (!base.pointer || clikeIsVoidPointer(&base))) {
        char name[96];
        problem("Type", &n->token, "a %s has no elements to index", label(&base, name, sizeof(name)));
        return unknownType();
    }
    long long index;
    for (int i = 0; i < n->child_count && base.dims > 0; i++) {
        if (base.dim[i] > 0 && clikeConstValue(n->children[i], &index) && (index < 0 || index > base.dim[i])) {
            problem("Type", &n->children[i]->token, "index %lld is outside the array, whose last index is %d", index,
                    base.dim[i] - 1);
        }
    }
    return elementOf(&base, n->child_count);
}

// The field `name` of a struct; `*inside`: the field without a name whose struct or union has it, or NULL.
static ASTNodeClike *findField(const ClikeStruct *record, const ClikeToken *name, ASTNodeClike **inside) {
    const ASTNodeClike *decl = record->decl;
    *inside = NULL;
    for (int i = 0; decl && i < decl->child_count; i++) {
        if (name->length > 0 && sameName(name, decl->children[i]->token.lexeme, decl->children[i]->token.length)) return decl->children[i];
    }
    for (int i = 0; decl && i < decl->child_count; i++) {
        ASTNodeClike *field = decl->children[i], *deeper;
        if (field->token.length == 0 && isRecord(&field->ctype) && findField(field->ctype.record, name, &deeper)) return *inside = field;
    }
    return NULL;
}

static ASTNodeClike *memberNode(ASTNodeClike *object, ASTNodeClike *field, ClikeToken at) {
    ASTNodeClike *member = newASTNodeClike(TCAST_MEMBER, at);
    member->token.type = CLIKE_TOKEN_DOT;
    member->token.lexeme = ".";
    member->token.length = 1;
    setLeftClike(member, object);
    setRightClike(member, newASTNodeClike(TCAST_IDENTIFIER, field->token));
    member->right->decl = field;
    clikeSetType(member->right, field->ctype);
    clikeSetType(member, field->ctype);
    return member;
}

static ClikeType checkMember(ASTNodeClike *n) {
    if (n->right->token.length == 0) { // Made below
        check(n->left);
        return n->right->ctype;
    }
    bool arrow = n->token.type == CLIKE_TOKEN_ARROW;
    ClikeType base = check(n->left);
    if (isUnknown(&base)) return base;
    if (arrow && isArrayType(&base) && base.dims == 1 && !base.pointer) {
        // An array's name is its first element's address: points->x is points[0].x
        ASTNodeClike *first = newASTNodeClike(TCAST_ARRAY_ACCESS, n->token);
        setLeftClike(first, n->left);
        addChildClike(first, zeroNode(n->token));
        setLeftClike(n, first);
        n->token.type = CLIKE_TOKEN_DOT;
        n->token.lexeme = ".";
        n->token.length = 1;
        base = check(first);
        arrow = false;
    }
    bool pointer = base.pointer && base.more == 0 && !base.whole && base.dims == 0;
    if (base.base != TYPE_RECORD || (!pointer && !isRecord(&base))) {
        char name[96];
        problem("Type", &n->token, "a %s has no fields", label(&base, name, sizeof(name)));
        return unknownType();
    }
    if (pointer != arrow) {
        problem("Type", &n->token, pointer ? "a pointer's fields are reached with '->', not '.'"
                                           : "a struct's fields are reached with '.', not '->'");
        return unknownType();
    }
    const ClikeToken *field = &n->right->token;
    const ASTNodeClike *decl = base.record->decl;
    if (!decl) {
        problem("Type", &n->token, "struct '%s' is not defined", base.record->name);
        return unknownType();
    }
    ASTNodeClike *inside, *found = findField(base.record, field, &inside);
    if (inside) {
        ClikeToken op = n->token;
        ASTNodeClike *inner = memberNode(n->left, inside, op);
        inner->token = op;
        setLeftClike(n, inner);
        n->token.type = CLIKE_TOKEN_DOT;
        n->token.lexeme = ".";
        n->token.length = 1;
        return checkMember(n);
    }
    if (found) {
        n->right->decl = found;
        clikeSetType(n->right, found->ctype);
        return found->ctype;
    }
    char name[96];
    ClikeType plain = clikeScalar(TYPE_RECORD);
    plain.record = base.record;
    clikeTypeName(&plain, name, sizeof(name));
    char *space = base.record->unnamed ? NULL : strchr(name, ' ');
    if (space) problem("Type", field, "%.*s '%s' has no field '%.*s'", (int)(space - name), name, space + 1, field->length, field->lexeme);
    else problem("Type", field, "%s has no field '%.*s'", name, field->length, field->lexeme);
    return unknownType();
}

static void checkSignature(ASTNodeClike *decl);

static ClikeType functionPointer(ASTNodeClike *decl) {
    checkSignature(decl);
    ClikeType types[CLIKE_MAX_PARAMETERS];
    const ASTNodeClike *list = decl->left;
    for (int i = 0; i < list->child_count; i++) types[i] = list->children[i]->ctype;
    return clikeFunctionType(decl->ctype, types, list->child_count, list->has_value);
}

static Function *loadLibrary(const ClikeToken *name);

static ClikeType checkIdentifier(ASTNodeClike *n) {
    if (n->initial) return n->decl->ctype; // The variable an initialiser list is for
    Binding *found = lookUp(&n->token);
    if (found) {
        n->decl = found->decl;
        if (found->decl && found->decl->is_extern) found->decl->checked = true; // It has to be defined somewhere
        return found->decl ? found->decl->ctype : clikeScalar(TYPE_FILE);
    }
    if (sameNameAnyCase(&n->token, "NULL", 4)) {
        n->type = TCAST_NUMBER;
        n->token.int_val = 0;
        return clikePointerTo(clikeScalar(TYPE_VOID));
    }
    Function *function = findFunction(&n->token);
    const ClikeConstant *known = function ? NULL : clikeKnownConstant(n->token.lexeme, n->token.length);
    if (known) {
        n->type = TCAST_NUMBER;
        n->token.type = known->is_real ? CLIKE_TOKEN_FLOAT_LITERAL : CLIKE_TOKEN_NUMBER;
        n->token.int_val = known->number;
        n->token.float_val = known->real;
        return clikeScalar(known->type);
    }
    if (!function && sameName(&n->token, "errno", 5)) {
        n->type = TCAST_CALL;
        n->token.lexeme = "__cl_errno";
        n->token.length = 10;
        return check(n);
    }
    if (!function && !isBuiltinName(&n->token)) function = loadLibrary(&n->token);
    if (function) {
        function->called = true;
        function->decl->changed = true;
        n->decl = function->decl;
        return functionPointer(function->decl); // Its address
    }
    problem("Scope", &n->token, "undefined variable '%.*s'", n->token.length, n->token.lexeme);
    return unknownType();
}

bool clikeIsLvalue(const ASTNodeClike *n) {
    switch (n->type) {
        case TCAST_IDENTIFIER: return !n->decl || (n->decl->type != TCAST_FUN_DECL && n->decl->type != TCAST_ENUM_CONST);
        case TCAST_DEREF: return true;
        case TCAST_ARRAY_ACCESS: return clikeIsPointer(&n->left->ctype) || clikeIsLvalue(n->left);
        case TCAST_MEMBER: return n->token.type == CLIKE_TOKEN_ARROW || clikeIsLvalue(n->left);
        default: return false;
    }
}

// Reports an assignment to a const variable, or through a pointer to const.
static bool refuseConst(const ASTNodeClike *target) {
    const ASTNodeClike *n = target;
    while (1) {
        const ASTNodeClike *base = n->left;
        bool behind = n->type == TCAST_DEREF || (n->type == TCAST_MEMBER && n->token.type == CLIKE_TOKEN_ARROW) ||
                      (n->type == TCAST_ARRAY_ACCESS && clikeIsPointer(&base->ctype));
        if (behind) {
            if (!base->ctype.const_target) return false;
            problem("Type", &target->token, "cannot assign through a pointer to const");
            return true;
        }
        if (n->type != TCAST_ARRAY_ACCESS && n->type != TCAST_MEMBER) break;
        n = base;
    }
    if (n->type != TCAST_IDENTIFIER || !n->decl || !n->decl->is_const) return false;
    problem("Type", &n->token, "cannot assign to const variable '%.*s'", n->token.length, n->token.lexeme);
    return true;
}

static bool isBehind(const ASTNodeClike *n) {
    return n->type == TCAST_DEREF || n->type == TCAST_MEMBER ||
           (n->type == TCAST_ARRAY_ACCESS && clikeIsPointer(&n->left->ctype));
}

static void refuseAssignment(const ClikeToken *at, const ClikeType *to, const ClikeType *from) {
    char a[96], b[96];
    problem("Type", at, "cannot assign %s to %s", label(from, a, sizeof(a)), label(to, b, sizeof(b)));
}

static ClikeType binaryType(ASTNodeClike *n, ClikeTokenType op, ASTNodeClike *l, ASTNodeClike *r);

// The binary operator inside a compound assignment.
ClikeTokenType clikeAssignOperator(ClikeTokenType assignment) {
    switch (assignment) {
        case CLIKE_TOKEN_PLUS_PLUS:
        case CLIKE_TOKEN_PLUS_EQUAL: return CLIKE_TOKEN_PLUS;
        case CLIKE_TOKEN_MINUS_MINUS:
        case CLIKE_TOKEN_MINUS_EQUAL: return CLIKE_TOKEN_MINUS;
        case CLIKE_TOKEN_STAR_EQUAL: return CLIKE_TOKEN_STAR;
        case CLIKE_TOKEN_SLASH_EQUAL: return CLIKE_TOKEN_SLASH;
        case CLIKE_TOKEN_PERCENT_EQUAL: return CLIKE_TOKEN_PERCENT;
        case CLIKE_TOKEN_BIT_AND_EQUAL: return CLIKE_TOKEN_BIT_AND;
        case CLIKE_TOKEN_BIT_OR_EQUAL: return CLIKE_TOKEN_BIT_OR;
        case CLIKE_TOKEN_BIT_XOR_EQUAL: return CLIKE_TOKEN_BIT_XOR;
        case CLIKE_TOKEN_SHL_EQUAL: return CLIKE_TOKEN_SHL;
        case CLIKE_TOKEN_SHR_EQUAL: return CLIKE_TOKEN_SHR;
        default: return CLIKE_TOKEN_EQUAL;
    }
}

static void noteChange(ASTNodeClike *target) {
    if (target->type == TCAST_IDENTIFIER && target->decl) target->decl->changed = true;
}

static ClikeType checkAssign(ASTNodeClike *n) {
    ClikeType to = check(n->left);
    ClikeType from = check(n->right);
    noteChange(n->left);
    if (n->token.type == CLIKE_TOKEN_EQUAL && n->left->type == TCAST_CALL && sameName(&n->left->token, "__cl_errno", 10)) {
        // errno = x: the function that reads it sets it when it is given a value
        if (!isUnknown(&from) && !clikeIsInt(&from)) refuseAssignment(&n->token, &to, &from);
        n->type = TCAST_CALL;
        n->token = n->left->token;
        freeASTClike(n->left);
        ASTNodeClike *value = n->right;
        n->left = n->right = NULL;
        addChildClike(n, value);
        return to;
    }
    if (!isUnknown(&to) && !clikeIsLvalue(n->left)) {
        problem("Type", &n->token, "the left side of '%.*s' is not something that can be assigned to", n->token.length,
                n->token.lexeme);
        return unknownType();
    }
    if (isUnknown(&to) || (!n->initial && refuseConst(n->left))) return to;
    bool truth = n->left->var_type == TYPE_BOOLEAN && isPlain(&to); // check() calls a bool an int
    ClikeTokenType op = clikeAssignOperator(n->token.type);
    if (op != CLIKE_TOKEN_EQUAL) {
        if (isUnknown(&from)) return to;
        ClikeType result = binaryType(n, op, n->left, n->right);
        // C cuts the result to the variable's type: i *= 1.5
        if (!isUnknown(&result) && !(isNumber(&to) && isNumber(&result)) && clikeTypeVar(&to) != clikeTypeVar(&result)) {
            refuseAssignment(&n->token, &to, &result);
        }
        return to;
    }
    if (n->initial && n->right->type == TCAST_STRING && isArrayType(&to) && to.dims == 1 && !to.pointer && to.base == TYPE_CHAR) {
        if (n->right->token.length > to.dim[0]) problem("Type", &n->right->token, "the text is longer than the array");
        return to;
    }
    if (truth) to.base = TYPE_BOOLEAN;
    if (!fits(&to, n->right, isBehind(n->left))) refuseAssignment(n->initial ? &n->right->token : &n->token, &to, &from);
    return to;
}

static const char *operatorText(const ClikeToken *t, char *buffer, size_t size) {
    snprintf(buffer, size, "%.*s", t->length, t->lexeme);
    return buffer;
}

static ClikeType refuseOperands(ASTNodeClike *n, const ClikeType *a, const ClikeType *b) {
    char left[96], right[96], op[8];
    problem("Type", &n->token, "'%s' does not work on %s and %s", operatorText(&n->token, op, sizeof(op)),
            label(a, left, sizeof(left)), label(b, right, sizeof(right)));
    return unknownType();
}

static bool isAddress(const ClikeType *t) {
    return clikeIsPointer(t) || isArrayType(t);
}

// An array's name as the pointer to its first element that C makes of it.
static ClikeType decayed(const ClikeType *t) {
    if (!isArrayType(t)) return *t;
    ClikeType first = elementOf(t, 1);
    return clikePointerTo(first);
}

static ClikeType binaryType(ASTNodeClike *n, ClikeTokenType op, ASTNodeClike *l, ASTNodeClike *r) {
    ClikeType a = l->ctype, b = r->ctype;
    if (isUnknown(&a) || isUnknown(&b)) {
        switch (op) {
            case CLIKE_TOKEN_EQUAL_EQUAL: case CLIKE_TOKEN_BANG_EQUAL: case CLIKE_TOKEN_LESS:
            case CLIKE_TOKEN_LESS_EQUAL: case CLIKE_TOKEN_GREATER: case CLIKE_TOKEN_GREATER_EQUAL:
            case CLIKE_TOKEN_AND_AND: case CLIKE_TOKEN_OR_OR:
                return clikeScalar(TYPE_INT32);
            default:
                return unknownType();
        }
    }
    bool numbers = isNumber(&a) && isNumber(&b);
    bool ints = clikeIsInt(&a) && clikeIsInt(&b);
    ClikeType common = clikeScalar(numbers ? clikeCommonType(a.base, b.base) : TYPE_UNKNOWN);
    switch (op) {
        case CLIKE_TOKEN_PLUS: {
            if (numbers) return common;
            if (clikeIsText(&a) || clikeIsText(&b)) {
                const ClikeType *other = clikeIsText(&a) ? &b : &a;
                if (clikeIsText(other) || isNumber(other) || clikeIsCharPointer(other) || clikeIsCharArray(other)) {
                    return clikeScalar(TYPE_UNICODE_STRING);
                }
                break;
            }
            const ClikeType *address = isAddress(&a) ? &a : &b;
            const ClikeType *steps = address == &a ? &b : &a;
            if (!isAddress(address) || !clikeIsInt(steps)) break;
            ClikeType p = decayed(address);
            if (p.whole && address == &a && n->parent && n->parent->type == TCAST_DEREF && n->parent->left == n) {
                // *(table + i) is table[i]
                n->type = TCAST_ARRAY_ACCESS;
                ASTNodeClike *index = n->right;
                n->right = NULL;
                addChildClike(n, index);
                return elementOf(&a, 1);
            }
            if (p.whole || clikeIsVoidPointer(&p)) {
                problem("Type", &n->token, "arithmetic on a pointer to %s is not supported", p.whole ? "a whole array" : "void");
                return unknownType();
            }
            return p;
        }
        case CLIKE_TOKEN_MINUS: {
            if (numbers) return common;
            if (!isAddress(&a)) break;
            ClikeType p = decayed(&a);
            if (p.whole || clikeIsVoidPointer(&p)) {
                problem("Type", &n->token, "arithmetic on a pointer to %s is not supported", p.whole ? "a whole array" : "void");
                return unknownType();
            }
            if (clikeIsInt(&b)) return p;
            if (!isAddress(&b)) break;
            ClikeType q = decayed(&b);
            if (p.base != q.base || p.record != q.record || p.more != q.more) break;
            return clikeScalar(TYPE_INT64);
        }
        case CLIKE_TOKEN_STAR:
        case CLIKE_TOKEN_SLASH:
            if (numbers) return common;
            break;
        case CLIKE_TOKEN_PERCENT:
        case CLIKE_TOKEN_BIT_AND:
        case CLIKE_TOKEN_BIT_OR:
        case CLIKE_TOKEN_BIT_XOR:
            if (ints) return common;
            break;
        case CLIKE_TOKEN_SHL:
        case CLIKE_TOKEN_SHR:
            if (ints) return clikeScalar(clikePromotedType(a.base));
            break;
        case CLIKE_TOKEN_EQUAL_EQUAL:
        case CLIKE_TOKEN_BANG_EQUAL:
        case CLIKE_TOKEN_LESS:
        case CLIKE_TOKEN_LESS_EQUAL:
        case CLIKE_TOKEN_GREATER:
        case CLIKE_TOKEN_GREATER_EQUAL: {
            bool equality = op == CLIKE_TOKEN_EQUAL_EQUAL || op == CLIKE_TOKEN_BANG_EQUAL;
            if (numbers) return clikeScalar(TYPE_INT32);
            if ((clikeIsInt(&a) && isOneCharText(r)) || (clikeIsInt(&b) && isOneCharText(l))) return clikeScalar(TYPE_INT32);
            bool chars_a = clikeIsCharPointer(&a) || clikeIsCharArray(&a);
            bool chars_b = clikeIsCharPointer(&b) || clikeIsCharArray(&b);
            if ((chars_a && r->type == TCAST_STRING) || (chars_b && l->type == TCAST_STRING)) {
                problem("Type", &n->token, "'%.*s' compares addresses, not text; use strcmp(a, b)", n->token.length, n->token.lexeme);
                return clikeScalar(TYPE_INT32);
            }
            if (clikeIsText(&a) || clikeIsText(&b)) {
                const ClikeType *other = clikeIsText(&a) ? &b : &a;
                if (clikeIsText(other) || (clikeIsInt(other) && other->base == TYPE_CHAR) || chars_a || chars_b) {
                    return clikeScalar(TYPE_INT32);
                }
                // Allowed, though a str is never NULL
                if (equality && other->base == TYPE_VOID && (clikeIsNull(l) || clikeIsNull(r))) return clikeScalar(TYPE_INT32);
                break;
            }
            bool none = clikeIsNull(l) || clikeIsNull(r);
            if (isFile(&a) || isFile(&b)) {
                if (equality && none) return clikeScalar(TYPE_INT32);
                break;
            }
            if (clikeIsFunctionPointer(&a) || clikeIsFunctionPointer(&b)) {
                const ClikeType *f = clikeIsFunctionPointer(&a) ? &a : &b;
                if (equality && functionFits(f, f == &a ? r : l)) return clikeScalar(TYPE_INT32);
                break;
            }
            if (isAddress(&a) || isAddress(&b)) {
                if (equality && (clikeIsNull(l) || clikeIsNull(r))) return clikeScalar(TYPE_INT32);
                if (!isAddress(&a) || !isAddress(&b)) break;
                ClikeType p = decayed(&a), q = decayed(&b);
                bool any = clikeIsVoidPointer(&p) || clikeIsVoidPointer(&q);
                if (any || (p.base == q.base && p.record == q.record && p.more == q.more)) return clikeScalar(TYPE_INT32);
                break;
            }
            if (equality && isPlain(&a) && isPlain(&b) && a.base == b.base && a.base != TYPE_RECORD && a.base != TYPE_VOID) {
                return clikeScalar(TYPE_INT32);
            }
            break;
        }
        default:
            break;
    }
    return refuseOperands(n, &a, &b);
}

ClikeType clikeOperatorType(ASTNodeClike *n, ClikeTokenType op) {
    return binaryType(n, op, n->left, n->right);
}

static bool isTruthOperator(ClikeTokenType op) {
    switch (op) {
        case CLIKE_TOKEN_EQUAL_EQUAL: case CLIKE_TOKEN_BANG_EQUAL: case CLIKE_TOKEN_LESS:
        case CLIKE_TOKEN_LESS_EQUAL: case CLIKE_TOKEN_GREATER: case CLIKE_TOKEN_GREATER_EQUAL:
        case CLIKE_TOKEN_AND_AND: case CLIKE_TOKEN_OR_OR: case CLIKE_TOKEN_BANG:
            return true;
        default:
            return false;
    }
}

static ClikeType checkTernary(ASTNodeClike *n) {
    checkCondition(n->left);
    ClikeType a = check(n->right), b = check(n->third);
    if (isUnknown(&a)) return b;
    if (isUnknown(&b)) return a;
    if (isNumber(&a) && isNumber(&b)) {
        return a.base == b.base && a.base != TYPE_BOOLEAN ? clikeScalar(a.base) : clikeScalar(clikeCommonType(a.base, b.base));
    }
    if ((clikeIsText(&a) || clikeIsText(&b)) && fits(clikeIsText(&a) ? &a : &b, clikeIsText(&a) ? n->third : n->right, false)) {
        return clikeScalar(TYPE_UNICODE_STRING);
    }
    if (isAddress(&a) || isAddress(&b)) {
        ClikeType p = decayed(clikeIsNull(n->right) ? &b : &a);
        ASTNodeClike *other = clikeIsNull(n->right) ? n->right : n->third;
        if (isAddress(&p) && pointerFits(&p, other)) return p;
    }
    if (clikeIsFunctionPointer(&a) && functionFits(&a, n->third)) return a;
    if (clikeIsFunctionPointer(&b) && functionFits(&b, n->right)) return b;
    if (clikeSameType(&a, &b)) return a;
    char left[96], right[96];
    problem("Type", &n->token, "the two results of '?:' do not go together: %s and %s", label(&a, left, sizeof(left)),
            label(&b, right, sizeof(right)));
    return unknownType();
}

static void checkDeclaredType(ASTNodeClike *decl, bool may_be_dynamic);
static void checkList(ASTNodeClike *decl);

/* (struct P){1, 2} is a variable without a name, made at the start of the function. Here it becomes
 * `its values are set, the variable`. */
static ClikeType checkLiteral(ASTNodeClike *n) {
    if (!currentFunction) {
        problem("Type", &n->token, "a value (type){...} can only stand inside a function");
        return unknownType();
    }
    ClikeToken name = n->token;
    name.type = CLIKE_TOKEN_IDENTIFIER;
    name.lexeme = "literal";
    name.length = 7;
    ASTNodeClike *decl = newASTNodeClike(TCAST_VAR_DECL, name);
    decl->array_dim_exprs = n->array_dim_exprs;
    decl->dim_count = n->dim_count;
    n->array_dim_exprs = NULL;
    n->dim_count = 0;
    for (int i = 0; i < decl->dim_count; i++) {
        if (decl->array_dim_exprs[i]) decl->array_dim_exprs[i]->parent = decl;
    }
    clikeSetType(decl, n->ctype);
    decl->hoisted = true;
    decl->name_tag = 2000000 + madeNames++;
    addChildClike(currentFunction, decl);
    setLeftClike(decl, n->left);
    n->left = NULL;
    checkDeclaredType(decl, false);
    checkList(decl);
    ASTNodeClike *values = decl->left;
    decl->left = NULL;
    ASTNodeClike *variable = newASTNodeClike(TCAST_IDENTIFIER, name);
    variable->decl = decl;
    variable->initial = true;
    n->type = TCAST_COMMA;
    if (values && values->type != TCAST_INIT_LIST) { // (int){5}
        ASTNodeClike *set = newASTNodeClike(TCAST_ASSIGN, n->token);
        set->token.type = CLIKE_TOKEN_EQUAL;
        set->token.lexeme = "=";
        set->token.length = 1;
        set->initial = true;
        setLeftClike(set, cloneASTClike(variable));
        setRightClike(set, values);
        check(set);
        values = set;
    } else if (values) {
        for (int i = 0; i < values->child_count; i++) check(values->children[i]);
    }
    setLeftClike(n, values);
    setRightClike(n, variable);
    return check(variable);
}

static ClikeType checkCast(ASTNodeClike *n) {
    if (n->dim_count > 0 && !(n->left && n->left->type == TCAST_INIT_LIST)) checkDeclaredType(n, false);
    if (n->left && n->left->type == TCAST_INIT_LIST) return checkLiteral(n);
    ClikeType to = n->ctype;
    if (!n->left) return to; // sizeof(type)
    ClikeType from = check(n->left);
    if (isUnknown(&from) || isVoid(&to)) return to;
    char a[96], b[96];
    if (isNumber(&to)) {
        if (isNumber(&from) || isOneCharText(n->left)) return to;
        if (clikeIsInt(&to) && (clikeIsPointer(&from) || clikeIsFunctionPointer(&from))) return to;
    } else if (clikeIsPointer(&to)) {
        if (pointerFits(&to, n->left)) return to;
        if (isAddress(&from)) {
            problem("Type", &n->token, "a cast from %s to %s is not supported", clikeTypeName(&from, a, sizeof(a)),
                    clikeTypeName(&to, b, sizeof(b)));
            return to;
        }
    } else if (fits(&to, n->left, true)) {
        return to;
    }
    problem("Type", &n->token, "cannot cast %s to %s", label(&from, a, sizeof(a)), label(&to, b, sizeof(b)));
    return to;
}

static void checkStruct(ClikeStruct *record, const ClikeToken *at);

static ClikeType checkSeeingAll(ASTNodeClike *n) {
    bool saw = seesStarting;
    seesStarting = true;
    ClikeType t = check(n);
    seesStarting = saw;
    return t;
}

static ClikeType checkSizeof(ASTNodeClike *n) {
    ClikeType t = checkSeeingAll(n->left);
    if (isPlain(&t) && n->left->type != TCAST_CAST && n->left->var_type == TYPE_BOOLEAN && clikeIsLvalue(n->left)) t.base = TYPE_BOOLEAN;
    if (t.record && t.record->decl && !t.pointer) checkStruct(t.record, &n->token);
    if (isUnknown(&t)) return clikeScalar(TYPE_UINT64);
    if (isRecord(&t) && t.record && !t.record->decl) {
        problem("Type", &n->token, "struct '%s' is not defined", t.record->name);
    }
    n->has_value = true;
    n->value = n->left->type == TCAST_STRING ? n->left->token.length + 1 : typeSize(&t);
    if (n->value <= 0) {
        n->has_value = false;
        problem("Type", &n->token, isVoid(&t) ? "void has no size" : "this array's size is only known when the program runs");
    }
    return clikeScalar(TYPE_UINT64);
}

static ClikeType checkAddress(ASTNodeClike *n) {
    ClikeType target = checkSeeingAll(n->left);
    if (n->left->type == TCAST_COMMA && n->left->right->initial) { // &(struct P){1, 2}
        ASTNodeClike *literal = n->left, *address = newASTNodeClike(TCAST_ADDR, n->token);
        n->type = TCAST_COMMA;
        setLeftClike(address, literal->right);
        setRightClike(n, address);
        setLeftClike(n, literal->left);
        literal->left = literal->right = NULL;
        freeASTClike(literal);
        return check(address);
    }
    noteChange(n->left);
    if (isUnknown(&target)) return target;
    if (n->left->type == TCAST_IDENTIFIER && n->left->decl && n->left->decl->type == TCAST_FUN_DECL) return target;
    if (!clikeIsLvalue(n->left)) {
        problem("Type", &n->token, "'&' needs a variable");
        return unknownType();
    }
    if (n->left->type == TCAST_ARRAY_ACCESS && clikeIsText(&n->left->left->ctype)) {
        problem("Type", &n->token, "a str's characters have no address; copy the text into a char array first");
        return unknownType();
    }
    if (target.whole || (target.pointer && target.dims > 1)) {
        problem("Type", &n->token, "a pointer to %s is not supported", target.whole ? "a pointer to an array" : "such an array");
        return unknownType();
    }
    if (isPlain(&target) && n->left->var_type == TYPE_BOOLEAN) target.base = TYPE_BOOLEAN;
    ClikeType result = clikePointerTo(target);
    result.const_target = n->left->type == TCAST_IDENTIFIER && n->left->decl && n->left->decl->is_const;
    return result;
}

static ClikeType checkDeref(ASTNodeClike *n) {
    bool sum = n->left->type == TCAST_BINOP;
    ClikeType t = check(n->left);
    if (isUnknown(&t) || clikeIsFunctionPointer(&t)) return t; // A function pointer is the function
    if (sum && n->left->type == TCAST_ARRAY_ACCESS) { // The addition was made the access that this stands for
        ASTNodeClike *access = n->left;
        n->type = TCAST_ARRAY_ACCESS;
        n->token = access->token;
        setLeftClike(n, access->left);
        access->left = NULL;
        for (int i = 0; i < access->child_count; i++) addChildClike(n, access->children[i]);
        access->child_count = 0;
        freeASTClike(access);
        return t;
    }
    if (isArrayType(&t) || (t.whole && t.dims > 1 && n->left->type != TCAST_ADDR)) {
        // *array is array[0]
        n->type = TCAST_ARRAY_ACCESS;
        addChildClike(n, zeroNode(n->token));
        return elementOf(&t, 1);
    }
    if (!clikeIsPointer(&t) || clikeIsVoidPointer(&t)) {
        char name[96];
        problem("Type", &n->token, "'*' needs a pointer to a value, not a %s", label(&t, name, sizeof(name)));
        return unknownType();
    }
    if (t.whole) {
        t.whole = false;
        return t;
    }
    return elementOf(&t, 1);
}

static bool argumentIs(char kind, ASTNodeClike *arg) {
    ClikeType t = arg->ctype;
    if (isUnknown(&t)) return true;
    bool text = clikeIsText(&t) || clikeIsCharPointer(&t) || clikeIsCharArray(&t) ||
                (isPlain(&t) && (t.base == TYPE_CHAR || t.base == TYPE_WIDECHAR)); // "a" and "ä" are characters
    switch (kind) {
        case 'i': return clikeIsInt(&t);
        case 's': return text;
        case 'S': return text || clikeIsInt(&t);
        case 't': return isPlain(&t) && t.base == TYPE_TASK;
        case 'm': return isPlain(&t) && t.base == TYPE_MEMORYSTREAM;
        case 'p': return clikeIsPointer(&t) || clikeIsNull(arg);
        case 'P': return clikeIsPointer(&t) || isArrayType(&t) || text || clikeIsNull(arg);
        case 'f': return isFile(&t);
        case 'B': return text || clikeIsNull(arg) || (isPlain(&t) && t.base == TYPE_MEMORYSTREAM);
        default: return true;
    }
}

static ClikeType builtinResult(ASTNodeClike *n, const char *name) {
    static const char *const kLikeArguments[] = {"abs", "sqr", "max", "min", "clamp"};
    if (builtinMatches(name, kLikeArguments, sizeof(kLikeArguments) / sizeof(kLikeArguments[0]))) {
        VarType type = TYPE_INT32;
        for (int i = 0; i < n->child_count; i++) {
            if (isNumber(&n->children[i]->ctype)) type = clikeCommonType(type, n->children[i]->ctype.base);
        }
        return clikeScalar(isRealType(type) ? TYPE_DOUBLE : type);
    }
    if (strcasecmp(name, "random") == 0 && n->child_count == 0) return clikeScalar(TYPE_DOUBLE);
    for (size_t i = 0; i < sizeof(kFunctionResults) / sizeof(kFunctionResults[0]); i++) {
        if (strcasecmp(name, kFunctionResults[i].name) != 0) continue;
        ClikeType result = clikeScalar(kFunctionResults[i].type);
        return result.base == TYPE_POINTER ? clikePointerTo(clikeScalar(TYPE_VOID)) : result;
    }
    if (clikeUsesCFiles() && strcmp(name, "fclose") == 0) return clikeScalar(TYPE_INT32);
    VarType type = builtinReturnType(name);
    if (type == TYPE_VOID) type = getBuiltinReturnType(clikeCanonicalBuiltinName(name));
    if ((type == TYPE_VOID || type == TYPE_UNKNOWN) && getBuiltinType(name) == BUILTIN_TYPE_FUNCTION) type = TYPE_INT32;
    if (type == TYPE_STRING) type = TYPE_UNICODE_STRING;
    if (type == TYPE_POINTER) return clikePointerTo(clikeScalar(TYPE_VOID));
    if (type == TYPE_ARRAY) return unknownType();
    return clikeScalar(type);
}

static void checkUserCall(ASTNodeClike *n, Function *function) {
    checkSignature(function->decl);
    ASTNodeClike *params = function->decl->left;
    int expected = params ? params->child_count : 0;
    if (n->child_count != expected) {
        problem("Type", &n->token, "'%.*s' takes %d argument%s, and this call has %d", n->token.length, n->token.lexeme,
                expected, expected == 1 ? "" : "s", n->child_count);
        return;
    }
    for (int i = 0; i < expected; i++) {
        const ClikeType *to = &params->children[i]->ctype;
        if (fits(to, n->children[i], false)) continue;
        char a[96], b[96];
        problem("Type", &n->children[i]->token, "argument %d of '%.*s' is %s, and the parameter is %s", i + 1,
                n->token.length, n->token.lexeme, label(&n->children[i]->ctype, a, sizeof(a)), label(to, b, sizeof(b)));
    }
}

// A call through a pointer to a function.
static ClikeType checkPointerCall(ASTNodeClike *n, const ClikeSignature *called) {
    for (int i = 0; i < n->child_count; i++) {
        ClikeType arg = check(n->children[i]);
        if (isVoid(&arg)) problem("Type", &n->children[i]->token, "argument %d has no value", i + 1);
    }
    if (called->open) return called->result;
    if (n->child_count != called->count) {
        problem("Type", &n->token, "this function takes %d argument%s, and the call has %d", called->count,
                called->count == 1 ? "" : "s", n->child_count);
        return called->result;
    }
    for (int i = 0; i < called->count; i++) {
        if (isVoid(&n->children[i]->ctype) || fits(&called->parameters[i], n->children[i], false)) continue;
        char a[96], b[96];
        problem("Type", &n->children[i]->token, "argument %d is %s, and the parameter is %s", i + 1,
                label(&n->children[i]->ctype, a, sizeof(a)), label(&called->parameters[i], b, sizeof(b)));
    }
    return called->result;
}

static bool isAllocation(const char *name) {
    return strcmp(name, "malloc") == 0 || strcmp(name, "calloc") == 0 || strcmp(name, "realloc") == 0;
}

static ClikeType checkCall(ASTNodeClike *n) {
    if (n->left) {
        ClikeType callee = check(n->left);
        if (clikeIsFunctionPointer(&callee)) return checkPointerCall(n, callee.function);
        for (int i = 0; i < n->child_count; i++) check(n->children[i]);
        if (isUnknown(&callee)) return callee;
        if (clikeIsInt(&callee)) return clikeScalar(TYPE_INT32); // It holds a function's address
        problem("Type", &n->token, "only a function can be called");
        return unknownType();
    }
    char name[128];
    tokenName(&n->token, name, sizeof(name));
    Binding *hiding = lookUp(&n->token);
    if (hiding && hiding->decl && clikeIsFunctionPointer(&hiding->decl->ctype)) {
        n->decl = hiding->decl;
        return checkPointerCall(n, hiding->decl->ctype.function);
    }
    Function *function = findFunction(&n->token);
    if (function && !function->decl->right && isBuiltinName(&n->token)) function = NULL; // builtins.h lists them
    bool variable_call = hiding && hiding->decl;
    if (!function && !variable_call && !isBuiltinName(&n->token)) function = loadLibrary(&n->token);
    for (int i = 0; i < n->child_count; i++) check(n->children[i]);
    if (isAllocation(name)) allocates = true;
    if (function) {
        function->called = true;
        n->decl = function->decl;
        checkUserCall(n, function);
        return function->decl->ctype;
    }

    for (int i = 0; i < n->child_count; i++) {
        ASTNodeClike *arg = n->children[i];
        noteChange(arg); // Some builtins set the variables they are given
        if (isVoid(&arg->ctype)) problem("Type", &arg->token, "argument %d of '%s' has no value", i + 1, name);
    }
    if (strcasecmp(name, "exit") == 0) {
        if (n->child_count > 1) problem("Type", &n->token, "exit expects at most 1 argument");
        else if (n->child_count == 1 && !argumentIs('i', n->children[0])) problem("Type", &n->token, "exit argument must be an integer");
        return clikeScalar(TYPE_VOID);
    }
    const bool rename = strcasecmp(name, "rename") == 0;
    if (rename || strcasecmp(name, "remove") == 0) {
        // C's take paths and return an int. With a file variable it is Pascal's erase or rename.
        const bool file = n->child_count > 0 && n->children[0]->ctype.base == TYPE_FILE;
        bool right = n->child_count == (rename ? 2 : 1);
        for (int i = file; right && i < n->child_count; i++) right = argumentIs('s', n->children[i]);
        if (!right) problem("Type", &n->token, "%s expects %s", name, rename ? "(from:string, to:string)" : "(path:string)");
        return clikeScalar(file ? TYPE_VOID : TYPE_INT32);
    }
    if (strcasecmp(name, "taskspawn") == 0 && n->child_count < 1) {
        problem("Type", &n->token, "taskspawn expects at least 1 argument (a procedure or closure)");
    }
    bool listed = false;
    for (size_t i = 0; i < sizeof(kArguments) / sizeof(kArguments[0]); i++) {
        if (strcasecmp(name, kArguments[i].name) != 0) continue;
        listed = true;
        int wanted = (int)strlen(kArguments[i].args);
        bool more = wanted > 0 && kArguments[i].args[wanted - 1] == '+';
        if (more) wanted--;
        bool right = more ? n->child_count >= wanted : n->child_count == wanted;
        for (int k = 0; right && k < wanted; k++) right = argumentIs(kArguments[i].args[k], n->children[k]);
        if (!right) problem("Type", &n->token, "%s expects %s", name, kArguments[i].expects);
        break;
    }
    if (listed || isBuiltinName(&n->token)) return builtinResult(n, name);
    for (size_t i = 0; i < sizeof(kFunctionResults) / sizeof(kFunctionResults[0]); i++) {
        if (strcasecmp(name, kFunctionResults[i].name) == 0) return clikeScalar(kFunctionResults[i].type);
    }
    Binding *variable = lookUp(&n->token);
    if (variable && variable->decl) {
        // A function's address in a variable. What it returns isn't known, so an int is assumed.
        n->decl = variable->decl;
        return clikeScalar(TYPE_INT32);
    }
    problem("Type", &n->token, "call to undefined function '%s'", name);
    return unknownType();
}

static ClikeType checkSpawn(ASTNodeClike *n) {
    ClikeType result = check(n->left);
    if (!isVoid(&result) && !isUnknown(&result)) problem("Type", &n->left->token, "spawned function must return void");
    if (n->left->child_count > 0) {
        fprintf(stderr, "Type warning: arguments to spawned function ignored at %s\n",
                pscalPlaceName(n->left->token.line, n->left->token.column));
        clike_warning_count++;
    }
    return clikeScalar(TYPE_INT32);
}

static ClikeType typeOf(ASTNodeClike *n) {
    switch (n->type) {
        case TCAST_NUMBER:
        case TCAST_STRING:
            return n->ctype;
        case TCAST_IDENTIFIER: return checkIdentifier(n);
        case TCAST_ARRAY_ACCESS: return checkAccess(n);
        case TCAST_MEMBER: return checkMember(n);
        case TCAST_ADDR: return checkAddress(n);
        case TCAST_DEREF: return checkDeref(n);
        case TCAST_ASSIGN: return checkAssign(n);
        case TCAST_TERNARY: return checkTernary(n);
        case TCAST_CAST: return checkCast(n);
        case TCAST_SIZEOF: return checkSizeof(n);
        case TCAST_CALL: return checkCall(n);
        case TCAST_THREAD_SPAWN: return checkSpawn(n);
        case TCAST_INIT_LIST: return clikeScalar(TYPE_VOID); // Checked with the variable it is for
        case TCAST_COMMA: {
            check(n->left);
            ClikeType t = check(n->right);
            if (isPlain(&t) && n->right->var_type == TYPE_BOOLEAN) t.base = TYPE_BOOLEAN;
            return t;
        }
        case TCAST_BINOP:
            if (n->token.type == CLIKE_TOKEN_AND_AND || n->token.type == CLIKE_TOKEN_OR_OR) {
                checkCondition(n->left);
                checkCondition(n->right);
                return clikeScalar(TYPE_INT32);
            }
            check(n->left);
            check(n->right);
            return binaryType(n, n->token.type, n->left, n->right);
        case TCAST_UNOP: {
            if (n->token.type == CLIKE_TOKEN_BANG) {
                checkCondition(n->left);
                return clikeScalar(TYPE_INT32);
            }
            ClikeType t = check(n->left);
            if (isUnknown(&t)) return t;
            if (clikeIsInt(&t) || (clikeIsReal(&t) && n->token.type != CLIKE_TOKEN_TILDE)) return clikeScalar(clikePromotedType(t.base));
            char name[96];
            problem("Type", &n->token, "'%.*s' does not work on a %s", n->token.length, n->token.lexeme, label(&t, name, sizeof(name)));
            return unknownType();
        }
        default:
            return unknownType();
    }
}

// Works out and notes an expression's type. The VM's comparisons and some builtins give a boolean where
// C has an int: ctype is the int, var_type says it is a boolean there.
static ClikeType check(ASTNodeClike *n) {
    if (!n || tooDeep(&n->token)) return unknownType();
    ClikeType t = typeOf(n);
    bool truth = isPlain(&t) && t.base == TYPE_BOOLEAN;
    if (truth) t.base = TYPE_INT32;
    if ((n->type == TCAST_BINOP || n->type == TCAST_UNOP) && isTruthOperator(n->token.type)) truth = true;
    clikeSetType(n, t);
    if (truth) n->var_type = TYPE_BOOLEAN;
    return t;
}

// ---- Declarations and statements ----

// Works out a declaration's dimensions and refuses a type that no variable can have.
static void checkDeclaredType(ASTNodeClike *decl, bool may_be_dynamic) {
    ClikeType t = decl->ctype;
    const ClikeToken *name = &decl->token;
    for (int i = 0; i < decl->dim_count; i++) {
        ASTNodeClike *size = decl->array_dim_exprs[i];
        long long value = 0;
        if (!size) {
            if (i == 0 && (decl->type == TCAST_PARAM || t.whole)) continue;
            if (i == 0 && decl->type == TCAST_VAR_DECL && decl->left && decl->left->type == TCAST_INIT_LIST) continue; // checkList
            if (i == 0 && decl->type == TCAST_VAR_DECL && decl->left && decl->left->type == TCAST_STRING && t.dims == 1) {
                t.dim[0] = decl->left->token.length + 1;
                continue;
            }
            problem("Type", name, "array '%.*s' needs a size", name->length, name->lexeme);
            t.base = TYPE_UNKNOWN;
            continue;
        }
        ClikeType size_type = check(size);
        if (clikeConstValue(size, &value)) {
            if (value <= 0 || value > INT_MAX) {
                problem("Type", &size->token, "array '%.*s' cannot have the size %lld", name->length, name->lexeme, value);
                t.base = TYPE_UNKNOWN;
            }
            t.dim[i] = (int)value;
        } else if (!isUnknown(&size_type) && !clikeIsInt(&size_type)) {
            problem("Type", &size->token, "an array's size must be a whole number");
            t.base = TYPE_UNKNOWN;
        } else if (!may_be_dynamic || t.dims > 1) {
            problem("Type", &size->token, "the size of array '%.*s' must be a constant", name->length, name->lexeme);
            t.base = TYPE_UNKNOWN;
        }
    }
    if (decl->type == TCAST_PARAM && t.dims > 0 && !t.whole) {
        // An array parameter is a pointer: to the first element, or with more dimensions to all of it
        if (t.dims > 1) {
            t.whole = true;
        } else {
            t.dims = 0;
            t.dim[0] = 0;
            t = clikePointerTo(t);
        }
        t.const_target = decl->is_const;
        decl->is_const = 0;
    }
    if (t.base == TYPE_VOID && !t.pointer) {
        problem("Type", name, "variable '%.*s' cannot be void", name->length, name->lexeme);
        t.base = TYPE_UNKNOWN;
    }
    if (t.base == TYPE_RECORD && !t.pointer && !t.whole) checkStruct(t.record, name);
    clikeSetType(decl, t);
}

static void checkStruct(ClikeStruct *record, const ClikeToken *at) {
    if (!record || record->checked || tooDeep(at)) return;
    if (!record->decl) {
        problem("Type", at, "struct '%s' is not defined", record->name);
        record->checked = true;
        return;
    }
    if (record->checking) {
        problem("Type", at, "%s '%s' cannot hold itself; use a pointer", record->is_union ? "union" : "struct", record->name);
        return;
    }
    record->checking = true;
    for (int i = 0; i < record->decl->child_count; i++) {
        ASTNodeClike *field = record->decl->children[i];
        if (field->token.length == 0) field->name_tag = 1000 + i;
        for (int k = 0; k < i && field->token.length > 0; k++) {
            const ClikeToken *other = &record->decl->children[k]->token;
            if (sameName(&field->token, other->lexeme, other->length)) {
                problem("Scope", &field->token, "duplicate field '%.*s'", field->token.length, field->token.lexeme);
            } else if (sameNameAnyCase(&field->token, other->lexeme, other->length)) {
                field->name_tag = i + 1; // The VM ignores case in a field's name
            }
        }
        checkDeclaredType(field, false);
        const ClikeType *t = &field->ctype;
        if (t->base == TYPE_RECORD && !t->pointer && !t->whole && t->record->levels > record->levels) record->levels = t->record->levels;
    }
    if (++record->levels == PSCAL_MAX_RECORD_EMBED_DEPTH + 1) {
        problem("Type", &record->decl->token, "struct '%s' holds more than %d structs inside each other", record->name,
                PSCAL_MAX_RECORD_EMBED_DEPTH);
    }
    record->checking = false;
    record->checked = true;
}

// ---- Initialiser lists ----

static bool isAggregate(const ClikeType *t) {
    return isArrayType(t) || isRecord(t);
}

// How many values a type holds one level down; -1 for an array whose list says it.
static long long memberCount(const ClikeType *t) {
    if (isArrayType(t)) return t->dim[0] > 0 ? t->dim[0] : -1;
    const ASTNodeClike *decl = t->record->decl;
    return !decl ? 0 : t->record->is_union && decl->child_count > 1 ? 1 : decl->child_count;
}

// Element or field `at` of `object`, which has the type `t`.
static ASTNodeClike *memberOf(const ASTNodeClike *object, const ClikeType *t, long long at, ClikeType *type) {
    ASTNodeClike *copy = cloneASTClike((ASTNodeClike *)object);
    if (isRecord(t)) {
        ASTNodeClike *field = t->record->decl->children[at];
        *type = field->ctype;
        return memberNode(copy, field, object->token);
    }
    ASTNodeClike *index = zeroNode(object->token);
    index->token.int_val = at;
    *type = elementOf(t, 1);
    if (copy->type != TCAST_ARRAY_ACCESS || copy->left->ctype.dims <= copy->child_count) {
        ASTNodeClike *access = newASTNodeClike(TCAST_ARRAY_ACCESS, object->token);
        setLeftClike(access, copy);
        copy = access;
    }
    addChildClike(copy, index); // m[1][2] is one access
    clikeSetType(copy, *type);
    return copy;
}

// `place = value` at the end of `out`; for a list, the assignments that it comes to.
static void placeValue(ASTNodeClike *place, const ClikeType *type, ASTNodeClike *value, ASTNodeClike *out);

static bool isTextFor(const ClikeType *type, const ASTNodeClike *value) {
    return value->type == TCAST_STRING && isArrayType(type) && type->dims == 1 && !type->pointer && type->base == TYPE_CHAR;
}

// Whether `value` is all of a struct or an array, and not the first of its parts.
static bool isWhole(const ClikeType *type, ASTNodeClike *value) {
    if (value->type == TCAST_INIT_LIST || !isAggregate(type) || isTextFor(type, value)) return true;
    if (value->type == TCAST_CAST && value->left && value->left->type == TCAST_INIT_LIST) return clikeSameType(&value->ctype, type);
    if (!isRecord(type)) return false;
    ClikeType from = check(value);
    return isRecord(&from) || isUnknown(&from);
}

static ASTNodeClike *takeChild(ASTNodeClike *list, int at) {
    ASTNodeClike *child = list->children[at];
    list->children[at] = NULL;
    child->parent = NULL;
    return child;
}

// Gives `place` its values from the list's children from `at` on; returns where the rest begin.
static int placeFrom(ASTNodeClike *place, const ClikeType *type, ASTNodeClike *list, int at, ASTNodeClike *out) {
    if (tooDeep(&list->token) || isWhole(type, list->children[at])) {
        placeValue(place, type, takeChild(list, at), out);
        return at + 1;
    }
    long long count = memberCount(type); // int m[2][2] = {1, 2, 3, 4}
    for (long long k = 0; k < count && at < list->child_count && list->children[at]->type != TCAST_DESIGNATED; k++) {
        ClikeType part;
        ASTNodeClike *member = memberOf(place, type, k, &part);
        at = placeFrom(member, &part, list, at, out);
    }
    freeASTClike(place);
    return at;
}

// Follows .x[2] from `place`, which it frees. *first: the element or field of `place` itself that it names.
static ASTNodeClike *designated(ASTNodeClike *place, ClikeType *type, const ASTNodeClike *path, long long *first) {
    for (int i = 0; i < path->child_count; i++) {
        ASTNodeClike *step = path->children[i], *inside = NULL;
        long long at = -1;
        if (step->type == TCAST_MEMBER) {
            const ASTNodeClike *field = isRecord(type) ? findField(type->record, &step->token, &inside) : NULL;
            const ASTNodeClike *decl = field ? type->record->decl : NULL;
            for (int k = 0; decl && k < decl->child_count; k++) {
                if (decl->children[k] == field) at = k;
            }
            if (at < 0) problem("Type", &step->token, "there is no field '%.*s' here", step->token.length, step->token.lexeme);
        } else {
            check(step->left);
            if (!isArrayType(type) || !clikeConstValue(step->left, &at) || at < 0 || (type->dim[0] > 0 && at >= type->dim[0])) {
                problem("Type", &step->token, "this is not an index of the array");
                at = -1;
            }
        }
        if (at < 0) {
            freeASTClike(place);
            return NULL;
        }
        if (i == 0) *first = at;
        ClikeType part;
        ASTNodeClike *member = memberOf(place, type, at, &part);
        freeASTClike(place);
        place = member;
        *type = part;
        if (inside) i--; // The field is in the struct without a name that this one is
    }
    return place;
}

// `place = {...}` for a struct or an array. Returns how many of its members the list reaches. Takes both.
static long long placeList(ASTNodeClike *place, const ClikeType *type, ASTNodeClike *list, ASTNodeClike *out) {
    long long count = memberCount(type), at = 0, reached = 0;
    if (list->child_count == 1 && list->children[0]->type != TCAST_DESIGNATED && isTextFor(type, list->children[0])) {
        reached = list->children[0]->token.length + 1;
        placeValue(place, type, takeChild(list, 0), out);
        freeASTClike(list);
        return reached;
    }
    for (int i = 0; i < list->child_count;) {
        ASTNodeClike *item = list->children[i];
        ClikeType part = *type;
        if (item->type == TCAST_DESIGNATED) {
            ASTNodeClike *member = designated(cloneASTClike(place), &part, item, &at);
            i++;
            if (!member) continue;
            ASTNodeClike *value = item->left;
            item->left = NULL;
            value->parent = NULL;
            placeValue(member, &part, value, out);
        } else if (count >= 0 && at >= count) {
            problem("Type", &item->token, "there are more values than the %s has room for", isRecord(type) ? "struct" : "array");
            break;
        } else {
            ASTNodeClike *member = memberOf(place, type, at, &part);
            i = placeFrom(member, &part, list, i, out);
        }
        if (++at > reached) reached = at;
    }
    freeASTClike(place);
    freeASTClike(list);
    return reached;
}

static void placeValue(ASTNodeClike *place, const ClikeType *type, ASTNodeClike *value, ASTNodeClike *out) {
    if (value->type == TCAST_CAST && value->left && value->left->type == TCAST_INIT_LIST && isAggregate(type) &&
        clikeSameType(&value->ctype, type)) {
        ASTNodeClike *list = value->left;
        value->left = NULL;
        list->parent = NULL;
        freeASTClike(value);
        value = list;
    }
    if (value->type == TCAST_INIT_LIST && isAggregate(type)) {
        placeList(place, type, value, out);
        return;
    }
    while (value->type == TCAST_INIT_LIST) { // int x = {5}
        if (value->child_count != 1 || value->children[0]->type == TCAST_DESIGNATED) {
            problem("Type", &value->token, "one value is wanted here");
            freeASTClike(place);
            freeASTClike(value);
            return;
        }
        ASTNodeClike *only = takeChild(value, 0);
        freeASTClike(value);
        value = only;
    }
    ASTNodeClike *set = newASTNodeClike(TCAST_ASSIGN, value->token);
    set->token.type = CLIKE_TOKEN_EQUAL;
    set->token.lexeme = "=";
    set->token.length = 1;
    set->initial = true;
    setLeftClike(set, place);
    setRightClike(set, value);
    addChildClike(out, set);
}

/* Turns the list that a variable starts with into the assignments it stands for; what it leaves out is zero. The
 * list says how large an array without a size is. */
static void checkList(ASTNodeClike *decl) {
    ASTNodeClike *list = decl->left;
    if (!list || list->type != TCAST_INIT_LIST || isUnknown(&decl->ctype)) return;
    decl->left = NULL;
    list->parent = NULL;
    ASTNodeClike *out = newASTNodeClike(TCAST_INIT_LIST, list->token);
    ASTNodeClike *variable = newASTNodeClike(TCAST_IDENTIFIER, decl->token);
    variable->decl = decl;
    variable->initial = true;
    ClikeType type = decl->ctype;
    clikeSetType(variable, type);
    if (isArrayType(&type) && type.dim[0] == 0) {
        type.dim[0] = (int)placeList(variable, &type, list, out);
        if (type.dim[0] == 0) problem("Type", &decl->token, "array '%.*s' needs a size", decl->token.length, decl->token.lexeme);
        clikeSetType(decl, type);
    } else {
        placeValue(variable, &type, list, out);
    }
    if (!isAggregate(&type)) { // int x = {5}
        ASTNodeClike *value = out->child_count > 0 ? out->children[0]->right : NULL;
        if (value) out->children[0]->right = NULL;
        freeASTClike(out);
        out = value;
    }
    setLeftClike(decl, out);
}

// ---- Variables ----

static bool usesLocals(const ASTNodeClike *n) {
    if (!n || clikeNoRoomFor(n)) return false;
    if (n->type == TCAST_IDENTIFIER && n->decl && !n->initial && !n->decl->is_static &&
        (n->decl->type == TCAST_PARAM || (n->decl->type == TCAST_VAR_DECL && !(n->decl->parent && n->decl->parent->type == TCAST_PROGRAM)))) {
        return true;
    }
    if (n->type == TCAST_SIZEOF) return false;
    if (usesLocals(n->left) || usesLocals(n->right) || usesLocals(n->third)) return true;
    for (int i = 0; i < n->child_count; i++) {
        if (usesLocals(n->children[i])) return true;
    }
    return false;
}

// extern int x; names a variable that stands elsewhere in the file, before or after it.
static void checkExtern(ASTNodeClike *decl, bool local) {
    const ClikeToken *name = &decl->token;
    for (int i = 0; i < decl->dim_count; i++) {
        if (!decl->array_dim_exprs[i]) return; // extern int a[]; says nothing that its definition doesn't
    }
    checkDeclaredType(decl, false);
    Binding *known = NULL;
    // The oldest of them, here and in checkVariable
    for (int i = newestBinding(name->lexeme, name->length); i >= 0; i = nameIndexOlder(&bindingNames, i)) {
        const Binding *b = &bindings.items[i];
        if (b->decl && b->decl->parent && b->decl->parent->type == TCAST_PROGRAM && sameName(name, b->name, b->length)) known = &bindings.items[i];
    }
    if (!known) {
        declare(decl);
    } else if (!isUnknown(&decl->ctype) && !clikeSameType(&decl->ctype, &known->decl->ctype)) {
        problem("Scope", name, "'%.*s' is declared with another type at %s", name->length, name->lexeme,
                pscalPlaceName(known->decl->token.line, 0));
    } else if (local) {
        ASTNodeClike *defined = known->decl;
        bindName(defined, name->lexeme, name->length);
    }
}

static void checkVariable(ASTNodeClike *decl, bool local) {
    if (decl->is_extern && !decl->left) {
        checkExtern(decl, local);
        return;
    }
    decl->is_extern = false;
    decl->is_static = local && decl->is_static; // Outside a function it only hides a name from other files
    decl->hoisted = local && !decl->is_static && currentFunction && currentFunction->uses_goto;
    checkDeclaredType(decl, local && !inSwitch && !decl->is_static);
    Binding *external = NULL;
    for (int i = local ? -1 : newestBinding(decl->token.lexeme, decl->token.length); i >= 0;
         i = nameIndexOlder(&bindingNames, i)) {
        Binding *b = &bindings.items[i];
        if (b->decl && b->decl->is_extern && sameName(&decl->token, b->name, b->length)) external = b;
    }
    if (!external) declare(decl);
    const ASTNodeClike *outer = startingVariable;
    startingVariable = decl;
    checkList(decl);
    if (decl->left && decl->left->type == TCAST_INIT_LIST) {
        for (int i = 0; i < decl->left->child_count; i++) check(decl->left->children[i]);
    } else if (decl->left) {
        ClikeType from = check(decl->left);
        const ClikeType *to = &decl->ctype;
        if (isTextFor(to, decl->left)) {
            if (decl->left->token.length > to->dim[0]) {
                problem("Type", &decl->left->token, "the text is longer than the array");
            }
        } else if (!isUnknown(to) && !fits(to, decl->left, false)) {
            refuseAssignment(&decl->left->token, to, &from);
        }
        long long value;
        if (decl->is_const && clikeIsInt(to) && clikeConstValue(decl->left, &value)) {
            decl->has_value = true;
            decl->value = clikeWrapToType(value, to->base);
        }
    }
    startingVariable = outer;
    if (decl->is_static) {
        if (usesLocals(decl->left)) {
            problem("Type", &decl->token, "the first value of static '%.*s' cannot use the function's own variables",
                    decl->token.length, decl->token.lexeme);
        }
        PUSH(statics, decl);
    }
    if (!external) return;
    if (!clikeSameType(&external->decl->ctype, &decl->ctype)) {
        problem("Scope", &decl->token, "'%.*s' is declared with another type at %s", decl->token.length, decl->token.lexeme,
                pscalPlaceName(external->decl->token.line, 0));
    }
    decl->name_tag = external->decl->name_tag;
    external->decl = decl;
}

// A name of an enum, whose value is a constant.
static void checkEnumConstant(ASTNodeClike *n) {
    long long value = lastEnumValue + 1;
    if (n->left) {
        check(n->left);
        if (!clikeConstValue(n->left, &value)) problem("Type", &n->left->token, "the value of '%.*s' must be a constant", n->token.length, n->token.lexeme);
    }
    lastEnumValue = value;
    if (value != (int32_t)value) clikeSetType(n, clikeScalar(TYPE_INT64));
    n->has_value = true;
    n->value = value;
    declare(n);
}

static void checkStatement(ASTNodeClike *n);

static void checkBody(ASTNodeClike *n) {
    bool outer = inSwitch;
    inSwitch = false;
    checkStatement(n);
    inSwitch = outer;
}

static void checkLoopBody(ASTNodeClike *n) {
    loopDepth++;
    breakDepth++;
    checkBody(n);
    loopDepth--;
    breakDepth--;
}

// A label of a switch on a str: a string that no earlier branch has.
static void checkTextLabel(ASTNodeClike *n, int at) {
    ASTNodeClike *text = n->children[at]->left;
    if (!isUnknown(&text->ctype) && !clikeIsText(&text->ctype)) {
        problem("Type", &text->token, "a case label must be a string here, as the switch is on a str");
    }
    for (int i = 0; i < at; i++) {
        const ASTNodeClike *other = n->children[i]->left;
        if (text->type == TCAST_STRING && other && other->type == TCAST_STRING && other->token.length == text->token.length &&
            memcmp(other->token.lexeme, text->token.lexeme, (size_t)text->token.length) == 0) {
            problem("Type", &text->token, "duplicate case value \"%.*s\"", text->token.length, text->token.lexeme);
            return;
        }
    }
}

static void checkSwitch(ASTNodeClike *n) {
    ClikeType value = check(n->left);
    bool text = clikeIsText(&value);
    if (!isUnknown(&value) && !clikeIsInt(&value) && !text) {
        char name[96];
        problem("Type", &n->left->token, "switch needs a whole number, a character or a str, not a %s", label(&value, name, sizeof(name)));
    }
    int outer = openScope();
    bool outer_switch = inSwitch;
    breakDepth++;
    ASTNodeClike *fallback = NULL;
    for (int i = 0; i < n->child_count; i++) {
        ASTNodeClike *branch = n->children[i];
        inSwitch = false;
        if (branch->left && text) {
            check(branch->left);
            checkTextLabel(n, i);
        } else if (branch->left) {
            check(branch->left);
            long long label_value, other;
            bool known = clikeConstValue(branch->left, &label_value);
            if (!known && isOneCharText(branch->left)) {
                label_value = (unsigned char)branch->left->token.lexeme[0];
                known = true;
            }
            if (!known) {
                problem("Type", &branch->left->token, "a case label must be a whole-number constant");
            } else {
                branch->has_value = true;
                branch->value = label_value;
                for (int k = 0; k < i; k++) {
                    if (n->children[k]->has_value && (other = n->children[k]->value) == label_value) {
                        problem("Type", &branch->left->token, "duplicate case value %lld", other);
                        break;
                    }
                }
            }
        } else if (fallback) {
            problem("Type", &branch->token, "a switch has only one default");
        } else {
            fallback = branch;
        }
        for (int k = 0; k < branch->child_count; k++) {
            inSwitch = true;
            if (branch->children[k]->type == TCAST_VAR_DECL) checkVariable(branch->children[k], true);
            else if (branch->children[k]->type == TCAST_ENUM_CONST) checkEnumConstant(branch->children[k]);
            else checkBody(branch->children[k]);
        }
    }
    breakDepth--;
    inSwitch = outer_switch;
    closeScope(outer);
}

static void checkStatement(ASTNodeClike *n) {
    if (!n || tooDeep(&n->token)) return;
    switch (n->type) {
        case TCAST_COMPOUND: {
            int outer = openScope();
            for (int i = 0; i < n->child_count; i++) checkStatement(n->children[i]);
            closeScope(outer);
            break;
        }
        case TCAST_VAR_DECL:
            checkVariable(n, true);
            break;
        case TCAST_ENUM_CONST:
            checkEnumConstant(n);
            break;
        case TCAST_LABEL:
            checkStatement(n->left);
            break;
        case TCAST_GOTO:
            for (int i = 0; i < labels.count && !n->decl; i++) {
                const ClikeToken *name = &labels.items[i]->token;
                if (sameName(&n->token, name->lexeme, name->length)) n->decl = labels.items[i];
            }
            if (!n->decl) problem("Scope", &n->token, "there is no label '%.*s' in this function", n->token.length, n->token.lexeme);
            break;
        case TCAST_EXPR_STMT:
            check(n->left);
            break;
        case TCAST_IF:
            checkCondition(n->left);
            checkBody(n->right);
            checkBody(n->third);
            break;
        case TCAST_WHILE:
            checkCondition(n->left);
            checkLoopBody(n->right);
            break;
        case TCAST_DO_WHILE:
            checkLoopBody(n->right);
            checkCondition(n->left);
            break;
        case TCAST_FOR: {
            int outer = openScope();
            if (n->left && n->left->type == TCAST_COMPOUND) {
                for (int i = 0; i < n->left->child_count; i++) checkStatement(n->left->children[i]);
            } else {
                checkStatement(n->left);
            }
            checkCondition(n->right);
            checkStatement(n->third);
            for (int i = 0; i < n->child_count; i++) checkLoopBody(n->children[i]);
            closeScope(outer);
            break;
        }
        case TCAST_SWITCH:
            checkSwitch(n);
            break;
        case TCAST_BREAK:
            if (breakDepth == 0) problem("Type", &n->token, "break outside a loop or a switch");
            break;
        case TCAST_CONTINUE:
            if (loopDepth == 0) problem("Type", &n->token, "continue outside a loop");
            break;
        case TCAST_RETURN: {
            const ClikeType *result = &currentFunction->ctype;
            const ClikeToken *name = &currentFunction->token;
            if (!n->left) {
                if (!isVoid(result)) problem("Type", &n->token, "'%.*s' has to return a value", name->length, name->lexeme);
                break;
            }
            ClikeType value = check(n->left);
            if (isVoid(result)) {
                problem("Type", &n->token, "'%.*s' is void and cannot return a value", name->length, name->lexeme);
            } else if (!fits(result, n->left, false)) {
                char a[96], b[96];
                problem("Type", &n->token, "return type %s does not match %s", label(&value, a, sizeof(a)),
                        label(result, b, sizeof(b)));
            }
            break;
        }
        case TCAST_THREAD_JOIN: {
            ClikeType t = check(n->left);
            if (!isUnknown(&t) && !clikeIsInt(&t)) problem("Type", &n->token, "join expects a thread's number (an int)");
            break;
        }
        default:
            check(n);
            break;
    }
}

static void collectLabels(ASTNodeClike *n) {
    if (!n || tooDeep(&n->token)) return;
    if (n->type == TCAST_LABEL) {
        for (int i = 0; i < labels.count; i++) {
            const ClikeToken *other = &labels.items[i]->token;
            if (sameName(&n->token, other->lexeme, other->length)) {
                problem("Scope", &n->token, "duplicate label '%.*s'", n->token.length, n->token.lexeme);
            }
        }
        PUSH(labels, n);
        n->name_tag = labels.count;
    }
    collectLabels(n->left);
    collectLabels(n->right);
    collectLabels(n->third);
    for (int i = 0; i < n->child_count; i++) collectLabels(n->children[i]);
}

// main() or main(int, char **)
static void checkMain(ASTNodeClike *function) {
    const ASTNodeClike *list = function->left;
    if (list->child_count == 0) return;
    const ClikeType *second = list->child_count > 1 ? &list->children[1]->ctype : NULL;
    if (list->child_count > 2 || !clikeIsInt(&list->children[0]->ctype) ||
        (second && !(second->pointer && second->more == 1 && second->base == TYPE_CHAR))) {
        problem("Type", &list->children[0]->token, "main has no parameters, or (int argc, char **argv)");
        return;
    }
    startsWithArguments = list->child_count == 2;
    if (!startsWithArguments) problem("Type", &list->children[0]->token, "main has no parameters, or (int argc, char **argv)");
}

static void checkFunction(ASTNodeClike *function) {
    if (!function->right) return;
    if (sameNameAnyCase(&function->token, "main", 4)) checkMain(function);
    labels.count = 0;
    if (function->uses_goto) collectLabels(function->right);
    int outer = openScope();
    currentFunction = function;
    loopDepth = breakDepth = 0;
    inSwitch = false;
    for (int i = 0; i < function->left->child_count; i++) declare(function->left->children[i]);
    // The body's own block is the parameters' scope: `int f(int a) { int a; }` declares a twice
    for (int i = 0; i < function->right->child_count; i++) checkStatement(function->right->children[i]);
    currentFunction = NULL;
    closeScope(outer);
}

static bool sameSignature(const ASTNodeClike *a, const ASTNodeClike *b) {
    if (!clikeSameType(&a->ctype, &b->ctype)) return false;
    if (a->left->child_count == 0 || b->left->child_count == 0) return true; // int f(); says nothing of them
    if (a->left->child_count != b->left->child_count) return false;
    for (int i = 0; i < a->left->child_count; i++) {
        const ClikeType *p = &a->left->children[i]->ctype, *q = &b->left->children[i]->ctype;
        if (!clikeSameType(p, q)) return false;
    }
    return true;
}

static void declareFunction(ASTNodeClike *decl) {
    Function *known = findFunction(&decl->token);
    const ClikeToken *name = &decl->token;
    if (!known) {
        if (nameIndexAdd(&functionNames, name->lexeme, (size_t)name->length)) PUSH(functions, (Function){decl, false});
    } else if (decl->right && known->decl->right) {
        problem("Scope", name, "duplicate function definition '%.*s'", name->length, name->lexeme);
    } else if (decl->right) {
        known->decl = decl;
    }
}

// Works out the types of a function's parameters and result, the first time it is met.
static void checkSignature(ASTNodeClike *decl) {
    if (decl->checked) return;
    decl->checked = true;
    for (int i = 0; i < decl->left->child_count; i++) checkDeclaredType(decl->left->children[i], false);
    if (isRecord(&decl->ctype)) checkStruct(decl->ctype.record, &decl->token);
    const ClikeToken *name = &decl->token;
    Function *known = findFunction(name);
    if (!known || known->decl == decl || isBuiltinName(name)) return;
    checkSignature(known->decl);
    if (!sameSignature(decl, known->decl)) {
        problem("Scope", name, "'%.*s' is declared with other types at %s", name->length, name->lexeme,
                pscalPlaceName(known->decl->token.line, 0));
    }
}

// ---- Imports ----

static char *clikeImportInDir(const char *dir, const char *orig_path) {
    size_t len = strlen(dir) + 1 + strlen(orig_path) + 1;
    char *path = (char *)malloc(len);
    if (!path) return NULL;
    snprintf(path, len, "%s/%s", dir, orig_path);
    FILE *f = fopen(path, "rb");
    if (f) { fclose(f); return path; }
    free(path);
    return NULL;
}

/* Where an import is: beside the file that imports it, the path as given, CLIKE_LIB_DIR, lib/clike
 * above the binary, then the install root. A malloc'd path, or NULL if none opens. */
static char *resolveImportPath(const char *orig_path, const char *importer) {
    const char *slash = importer && orig_path[0] != '/' ? strrchr(importer, '/') : NULL;
    if (slash) {
        char *dir = strndup(importer, (size_t)(slash - importer));
        char *beside = dir ? clikeImportInDir(dir, orig_path) : NULL;
        free(dir);
        if (beside) return beside;
    }
    FILE *f = fopen(orig_path, "rb");
    if (f) { fclose(f); return strdup(orig_path); }
    char *path = NULL;
    const char *lib_dir = getenv("CLIKE_LIB_DIR");
    if (lib_dir && *lib_dir) {
        path = clikeImportInDir(lib_dir, orig_path);
        if (path) return path;
    }
    char beside_binary[PATH_MAX];
    if (pscalLibDirBesideExecutable("clike", beside_binary, sizeof(beside_binary))) {
        path = clikeImportInDir(beside_binary, orig_path);
        if (path) return path;
    }
    return clikeImportInDir(PSCAL_CLIKE_LIB_DIR, orig_path);
}

// Loads an imported file, after the files it imports itself. One that is already there, or that is on its way to
// importing this one, is not loaded again.
void clikeLoadImport(const ASTNodeClike *import, const char *importer) {
    if (importsSeen.count == 0 && importer) {
        char *real = realpath(importer, NULL);
        if (real) PUSH(importsSeen, real); // A file that imports the program is a circle too
    }
    const char *name = import->text ? import->text : "";
    char *path = resolveImportPath(name, importer);
    char *source = path ? pscalReadTextFile(path, NULL) : NULL;
    if (!source) {
        const char *file = pscalFileOfLine(import->token.line);
        fprintf(stderr, "Could not open import '%s'%s%s\n", name, file ? " of " : "", file ? file : "");
        clike_error_count++;
        free(path);
        return;
    }
    char *real = realpath(path, NULL);
    if (!real) real = strdup(path);
    for (int k = 0; k < importsSeen.count; k++) {
        if (strcmp(importsSeen.items[k], real) != 0) continue;
        free(real);
        free(source);
        free(path);
        return;
    }
    PUSH(importsSeen, real);
    char *text = clikePreprocess(source, path, true);
    free(source);
    ParserClike parser;
    initParserClike(&parser, text ? text : "", path);
    ASTNodeClike *module = parseProgramClike(&parser);
    freeParserClike(&parser);
    PUSH(modules, (Module){path, text, module});
}

static void declareFunctions(ASTNodeClike *tree);

// Adds the function `name` of C's library to the program, if that has it; it is checked with the others at the end.
static Function *loadLibrary(const ClikeToken *name) {
    const char *source = clikeLibraryFunction(name->lexeme, name->length);
    if (!source) return NULL;
    ParserClike parser;
    clikeForgetNames(); // The program's typedefs mean nothing in it, and the program has been read
    initParserClike(&parser, source, NULL);
    parser.lexer.line = parser.current.line = parser.next.line = 0; // So that an error in it is put where it was called
    ASTNodeClike *module = parseProgramClike(&parser);
    freeParserClike(&parser);
    PUSH(modules, (Module){NULL, NULL, module});
    declareFunctions(module);
    return findFunction(name);
}

int clikeStaticCount(void) {
    return statics.count;
}

ASTNodeClike *clikeStatic(int index) {
    return statics.items[index];
}

bool clikeAllocates(void) {
    return allocates;
}

bool clikeStartsWithArguments(void) {
    return startsWithArguments;
}

int clikeModuleCount(void) {
    return modules.count;
}

const char *clikeModulePath(int index) {
    return index >= 0 && index < modules.count ? modules.items[index].path : NULL;
}

ASTNodeClike *clikeModuleTree(int index) {
    return index >= 0 && index < modules.count ? modules.items[index].tree : NULL;
}

// ---- The whole program ----

// Runs `each` on the trees of the imports and then of the program.
static void forEachTree(ASTNodeClike *program, void (*each)(ASTNodeClike *tree)) {
    for (int i = 0; i < modules.count; i++) each(modules.items[i].tree);
    each(program);
}

static void checkStructs(ASTNodeClike *tree) {
    for (int i = 0; i < tree->child_count; i++) {
        if (tree->children[i]->type == TCAST_STRUCT_DECL) checkStruct(tree->children[i]->ctype.record, &tree->children[i]->token);
    }
}

static void declareFunctions(ASTNodeClike *tree) {
    for (int i = 0; i < tree->child_count; i++) {
        if (tree->children[i]->type == TCAST_FUN_DECL) declareFunction(tree->children[i]);
    }
}

// In the order they are written, so that `int a[N]` finds the N before it.
static void checkGlobals(ASTNodeClike *tree) {
    for (int i = 0; i < tree->child_count; i++) {
        ASTNodeClike *decl = tree->children[i];
        if (decl->type == TCAST_FUN_DECL) checkSignature(decl);
        if (decl->type == TCAST_ENUM_CONST) checkEnumConstant(decl);
        if (decl->type != TCAST_VAR_DECL) continue;
        checkVariable(decl, false);
        Function *function = findFunction(&decl->token);
        if (function && sameName(&decl->token, function->decl->token.lexeme, function->decl->token.length)) {
            problem("Scope", &decl->token, "'%.*s' is already a function", decl->token.length, decl->token.lexeme);
        }
    }
}

static void checkFunctions(ASTNodeClike *tree) {
    for (int i = 0; i < tree->child_count; i++) {
        if (tree->children[i]->type == TCAST_FUN_DECL) checkFunction(tree->children[i]);
    }
}

static void clearTables(void) {
    free(bindings.items);
    nameIndexFree(&bindingNames);
    free(functions.items);
    nameIndexFree(&functionNames);
    free(spellings.items);
    free(labels.items);
    memset(&labels, 0, sizeof(labels));
    memset(&bindings, 0, sizeof(bindings));
    memset(&functions, 0, sizeof(functions));
    memset(&spellings, 0, sizeof(spellings));
    scopeStart = loopDepth = breakDepth = hoistedCount = 0;
    inSwitch = false;
    currentFunction = NULL;
}

void analyzeSemanticsClike(ASTNodeClike *program) {
    if (!program) return;
    clearTables();

    static const char *const kStreams[] = {"stdin", "stdout", "stderr"};
    for (size_t i = 0; i < sizeof(kStreams) / sizeof(kStreams[0]); i++) {
        bindName(NULL, kStreams[i], (int)strlen(kStreams[i]));
    }
    forEachTree(program, declareFunctions);
    forEachTree(program, checkGlobals);
    forEachTree(program, checkStructs);
    int imported = modules.count;
    forEachTree(program, checkFunctions);
    if (startsWithArguments) {
        ClikeToken start = {.lexeme = CLIKE_START_FUNCTION, .length = (int)strlen(CLIKE_START_FUNCTION)};
        loadLibrary(&start);
    }
    // What the program and the library's own functions use of the library
    for (int i = imported; i < modules.count; i++) {
        for (int k = 0; k < modules.items[i].tree->child_count; k++) checkSignature(modules.items[i].tree->children[k]);
        checkFunctions(modules.items[i].tree);
    }

    for (int i = 0; i < bindings.count; i++) {
        const ASTNodeClike *decl = bindings.items[i].decl;
        if (decl && decl->is_extern && decl->checked) {
            problem("Scope", &decl->token, "extern '%.*s' is not defined anywhere", decl->token.length, decl->token.lexeme);
        }
    }
    for (int i = 0; i < functions.count; i++) {
        const ASTNodeClike *decl = functions.items[i].decl;
        const ClikeToken *name = &decl->token;
        if (functions.items[i].called && !decl->right) {
            problem("Type", name, "'%.*s' is called but has no body", name->length, name->lexeme);
        }
    }
    clearTables();
}

void clikeResetSemanticsState(void) {
    clearTables();
    for (int i = 0; i < modules.count; i++) {
        freeASTClike(modules.items[i].tree);
        free(modules.items[i].source);
        free(modules.items[i].path);
    }
    free(statics.items);
    memset(&statics, 0, sizeof(statics));
    allocates = startsWithArguments = false;
    madeNames = 0;
    free(modules.items);
    memset(&modules, 0, sizeof(modules));
    for (int i = 0; i < importsSeen.count; i++) free(importsSeen.items[i]);
    free(importsSeen.items);
    memset(&importsSeen, 0, sizeof(importsSeen));
}
