#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include "clike/parser.h"
#include "clike/translate.h"
#include "compiler/compiler.h"
#include "compiler/bytecode_link.h"
#include "ast/ast.h"
#include "clike/builtins.h"
#include "clike/semantics.h"
#include "clike/opt.h"
#include "clike/preproc.h"
#include "clike/state.h"
#include "vm/vm.h"
#include "common/cli_help.h"
#include "core/cache.h"
#include "core/utils.h"
#include "symbol/symbol.h"
#include "core/globals.h"
#include "backend_ast/builtin.h"
#include "common/frontend_kind.h"
PSCAL_THREAD_LOCAL int clike_error_count = 0;
PSCAL_THREAD_LOCAL int clike_warning_count = 0;

static void initSymbolSystemClike(void) {
    globalSymbols = createHashTable();
    constGlobalSymbols = createHashTable();
    procedure_table = createHashTable();
    current_procedure_table = procedure_table;
}

static const char REPL_USAGE[] =
    "Usage: clike-repl\n"
    "Read lines of CLike and run each at once; one that is an expression shows its\n"
    "value. \":quit\" or the end of the input ends it.\n"
    "\n"
    "Options:\n"
    PSCAL_HELP_ABOUT;

int clike_repl_main(int argc, char **argv) {
    if (argc > 1) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            printf("%s", REPL_USAGE);
            return EXIT_SUCCESS;
        }
        if (strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "--version") == 0) {
            printf("Clike REPL Version: %s (latest tag: %s)\n", pscal_program_version_string(), pscal_git_tag_string());
            return EXIT_SUCCESS;
        }
        if (argv[1][0] == '-') {
            pscalUnknownOption("clike-repl", argv[1]);
        } else {
            fprintf(stderr, "%s", REPL_USAGE);
        }
        return EXIT_FAILURE;
    }
    FrontendKind previousKind = frontendPushKind(FRONTEND_KIND_CLIKE);
#define CLIKE_REPL_RETURN(value)        \
    do {                                \
        int __clike_rc = (value);       \
        frontendPopKind(previousKind);  \
        return __clike_rc;              \
    } while (0)
    // Do not change terminal state for clike REPL; rely on normal TTY buffering

    struct termios raw_termios;
    tcgetattr(STDIN_FILENO, &raw_termios);
    struct termios canon_termios = raw_termios;
    canon_termios.c_lflag |= (ICANON | ECHO);
    canon_termios.c_cc[VMIN] = 1;
    canon_termios.c_cc[VTIME] = 0;

    char line[1024];
    while (1) {
        tcsetattr(STDIN_FILENO, TCSANOW, &canon_termios);
        printf("clike> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw_termios);
        if (strncmp(line, ":quit", 5) == 0) break;

        int ended_with = -1;  // the status, when the line called exit() and that didn't end the process
        const char *prefix = "int main() {\n";
        const char *suffix = "\nreturn 0;\n}\n";
        size_t len = strlen(prefix) + strlen(line) + strlen(suffix) + 1;
        char *src = (char*)malloc(len);
        snprintf(src, len, "%s%s%s", prefix, line, suffix);

        char *pre_src = clikePreprocess(src, NULL, false);

        ParserClike parser; initParserClike(&parser, pre_src ? pre_src : src, NULL);
        ASTNodeClike *prog = parseProgramClike(&parser);
        freeParserClike(&parser);

        /*
         * An expression on its own (2 + 2;) is printed, by wrapping it in a printf whose format is
         * chosen once its type is known.
         */
        ASTNodeClike *echoed = NULL, *format = NULL;
        ASTNodeClike *body = prog->child_count == 1 && prog->children[0]->type == TCAST_FUN_DECL ? prog->children[0]->right : NULL;
        if (body && body->child_count >= 1) {
            ASTNodeClike *stmt = body->children[0];
            /* The final statement is the implicit 'return 0;' appended above. */
            ASTNodeClike *last = body->children[body->child_count - 1];
            if (last->type == TCAST_RETURN && stmt->type == TCAST_EXPR_STMT && stmt->left && stmt->left->type != TCAST_CALL) {
                echoed = stmt->left;
                ClikeToken name = echoed->token;
                name.type = CLIKE_TOKEN_IDENTIFIER;
                name.lexeme = "printf";
                name.length = 6;
                ClikeToken text = echoed->token;
                text.type = CLIKE_TOKEN_STRING;
                text.lexeme = "%lld\n";
                text.length = 5;
                ASTNodeClike *call = newASTNodeClike(TCAST_CALL, name);
                format = newASTNodeClike(TCAST_STRING, text);
                clikeSetType(format, clikeScalar(TYPE_UNICODE_STRING));
                addChildClike(call, format);
                addChildClike(call, echoed);
                setLeftClike(stmt, call);
            }
        }

        if (clike_error_count == 0) {
            initSymbolSystemClike();
            clikeRegisterBuiltins();
            analyzeSemanticsClike(prog);
        }
        if (clike_error_count == 0) {
            if (echoed && (clikeIsReal(&echoed->ctype) || clikeIsText(&echoed->ctype) || clikeIsCharPointer(&echoed->ctype))) {
                format->token.lexeme = clikeIsReal(&echoed->ctype) ? "%g\n" : "%s\n";
                format->token.length = 3;
            }
            prog = optimizeClikeAST(prog);
            BytecodeChunk chunk; initBytecodeChunk(&chunk);
            AST *shared_ast = translateClikeToShared(prog);
            bool compiled_ok = false;
            if (shared_ast) {
                annotateTypes(shared_ast, NULL, shared_ast);
                compiled_ok = compileASTToBytecode(shared_ast, &chunk);
            }
            // VM 2.0 Phase 2b (plan §5.7): the REPL never caches bytecode,
            // so there's no save-before-link ordering concern here -- just
            // link right after compiling, before execution.
            char link_err[256];
            if (!compiled_ok) {
                fprintf(stderr, "Compilation failed with errors. Snippet not executed.\n");
            } else if (!pscalLinkGlobalSlots(&chunk, link_err, sizeof(link_err))) {
                fprintf(stderr, "Compiler error: failed to link global slots: %s\n", link_err);
            } else {
                VM *vm = vmNew();
                if (vm) {
                    InterpretResult result = interpretBytecode(vm, &chunk, globalSymbols, constGlobalSymbols, procedure_table, 0);
                    if (atomic_load(&vm->ended_by_call) > 0) {
                        ended_with = vmRunExitStatus(vm, result);
                    }
                    vmDelete(vm);
                }
            }
            freeBytecodeChunk(&chunk);
            freeAST(shared_ast);
        }
        freeASTClike(prog);
        free(pre_src);
        free(src);
        clikeInvalidateGlobalState();
        vmForgetInterrupt();
        if (ended_with >= 0) {
            CLIKE_REPL_RETURN(ended_with);
        }
    }
    CLIKE_REPL_RETURN(EXIT_SUCCESS);
}
#undef CLIKE_REPL_RETURN

#ifndef PSCAL_NO_CLI_ENTRYPOINTS
int main(int argc, char **argv) {
    return clike_repl_main(argc, argv);
}
#endif
