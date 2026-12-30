#include "clike/builtins.h"
#include "clike/builtins/thread.h"
#include "backend_ast/builtin.h"
#include <string.h>
#include <strings.h>

const char* clikeCanonicalBuiltinName(const char *name) {
    if (!name) {
        return "";
    }

    // The VM exposes Pascal's `length` builtin for string length.  Map the
    // C-like `strlen` to that builtin so we don't need a backend change.
    if (strcasecmp(name, "strlen") == 0) {
        return "length";
    }
    // Provide `itoa` as a wrapper around Pascal's `str` builtin.
    if (strcasecmp(name, "itoa") == 0) {
        return "str";
    }
    // Map C-like `exit` to Pascal's `halt` so an optional exit code may be supplied.
    if (strcasecmp(name, "exit") == 0) {
        return "halt";
    }
    if (strcasecmp(name, "remove") == 0) {
        return "erase";
    }
    if (strcasecmp(name, "toupper") == 0) {
        return "upcase";
    }
    // C's string comparisons and error text, over the VM's Free Pascal
    // routines of the same meaning (<0, 0 or >0; the text of an errno).
    if (strcasecmp(name, "strcmp") == 0) {
        return "comparestr";
    }
    if (strcasecmp(name, "strcasecmp") == 0) {
        return "comparetext";
    }
    if (strcasecmp(name, "strerror") == 0) {
        return "syserrormessage";
    }
    return name;
}

int clikeGetBuiltinID(const char *name) {
    if (!name) return -1;
    const char* canonical = clikeCanonicalBuiltinName(name);
    return getBuiltinIDForCompiler(canonical);
}

void clikeRegisterBuiltins(void) {
    registerAllBuiltins();
    registerBuiltinFunction("scanf", AST_FUNCTION_DECL, NULL);
    /* C's names for what translate.c writes as calls of the VM's __cl_ functions */
    static const char *const kTranslated[] = {"malloc", "calloc", "realloc", "memcpy", "memmove", "memset", "memcmp",
                                              "fread", "fwrite", "sprintf", "snprintf", "sscanf", "fscanf"};
    for (size_t i = 0; i < sizeof(kTranslated) / sizeof(kTranslated[0]); i++) {
        registerBuiltinFunction(kTranslated[i], AST_FUNCTION_DECL, NULL);
    }
    registerBuiltinFunction("free", AST_PROCEDURE_DECL, NULL);
    registerBuiltinFunction("itoa", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("atoi", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("exit", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("remove", AST_PROCEDURE_DECL, NULL);
    registerBuiltinFunction("toupper", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("strcmp", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("strcasecmp", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("strerror", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("mstreamcreate", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("mstreamloadfromfile", AST_FUNCTION_DECL, NULL);
    /* Procedures, as pscal-core registers them. The kind picks the call
     * opcode (CALL_BUILTIN_PROC vs CALL_BUILTIN + POP), and a .pbc run by
     * pscalvm only has the core registrations -- a clike-only "function"
     * here compiles a POP that underflows there, and fails verification. */
    registerBuiltinFunction("mstreamsavetofile", AST_PROCEDURE_DECL, NULL);
    registerBuiltinFunction("mstreamfree", AST_PROCEDURE_DECL, NULL);
    registerBuiltinFunction("mstreambuffer", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("mstreamfromstring", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("mstreamappendbyte", AST_PROCEDURE_DECL, NULL);
    registerBuiltinFunction("fileexists", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("filesize", AST_FUNCTION_DECL, NULL);

    /* DOS/OS helpers */
    registerBuiltinFunction("exec", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("findfirst", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("findnext", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("getfattr", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("mkdir", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("rmdir", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("getenv", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("strinsert", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("strdelete", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("getdate", AST_PROCEDURE_DECL, NULL);  /* var params; see mstreamfree */
    registerBuiltinFunction("gettime", AST_PROCEDURE_DECL, NULL);
    registerBuiltinFunction("socketpeeraddr", AST_FUNCTION_DECL, NULL);

    /* Math helpers */
    registerBuiltinFunction("arctan", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("atan2", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("arcsin", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("arccos", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("cotan", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("power", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("log10", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("sinh", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("cosh", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("tanh", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("max", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("min", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("floor", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("ceil", AST_FUNCTION_DECL, NULL);

    /* C-like cast helpers */
    registerBuiltinFunction("int", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("double", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("float", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("char", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("bool", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("byte", AST_FUNCTION_DECL, NULL);
    /* synonyms to avoid parser conflicts with type tokens */
    registerBuiltinFunction("toint", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("todouble", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("tofloat", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("tochar", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("tobool", AST_FUNCTION_DECL, NULL);
    registerBuiltinFunction("tobyte", AST_FUNCTION_DECL, NULL);

    clikeRegisterThreadBuiltins();
}
