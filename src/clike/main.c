/*
 * Licensed under the Apache License, Version 2.0; see LICENSE.
 *
 * Earlier versions were released under the MIT License, and versions prior
 * to 2.22 under the Unlicense.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <signal.h>
#include "compiler/bytecode.h"
#include "compiler/bytecode_link.h"
#include "compiler/compiler.h"
#include "compiler/explore.h"
#include "vm/step.h"
#include "ast/ast.h"
#include "clike/parser.h"
#include "clike/translate.h"
#include "clike/builtins.h"
#include "clike/semantics.h"
#include "clike/state.h"
#include "clike/errors.h"
#include "clike/opt.h"
#include "clike/preproc.h"
#include "vm/vm.h"
#include "vm/vm_native.h"
#include "vm/vm_fx_policy.h"
#include "ext_builtins/plugin_loader.h"
#include "core/cache.h"
#include "core/bundle.h"
#include <pscal_paths.h>
#include "core/utils.h"
#include "core/build_info.h"
#include "symbol/symbol.h"
#include "core/globals.h"
#include "backend_ast/builtin.h"
#include "ext_builtins/dump.h"
#include "common/frontend_kind.h"
#include "common/path_virtualization.h"
#include <fcntl.h>
#include <unistd.h>

PSCAL_THREAD_LOCAL int clike_error_count = 0;
PSCAL_THREAD_LOCAL int clike_warning_count = 0;

static void clikeApplyBgRedirectionFromEnv(void) {
#if defined(PSCAL_TARGET_IOS)
    /* iOS shares process fds across threads; redirecting here would steal the shell's TTY.
     * Applets that need logging (e.g., simple_web_server) should handle PSCALI_BG_* themselves. */
    return;
#endif
    const char *stdout_path = getenv("PSCALI_BG_STDOUT");
    const char *stdout_append = getenv("PSCALI_BG_STDOUT_APPEND");
    const char *stderr_path = getenv("PSCALI_BG_STDERR");
    const char *stderr_append = getenv("PSCALI_BG_STDERR_APPEND");

    if (stdout_path && *stdout_path) {
        int flags = O_CREAT | O_WRONLY | ((stdout_append && strcmp(stdout_append, "1") == 0) ? O_APPEND : O_TRUNC);
        int fd = open(stdout_path, flags, 0666);
        if (fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            close(fd);
        }
    }
    if (stderr_path && *stderr_path) {
        int flags = O_CREAT | O_WRONLY | ((stderr_append && strcmp(stderr_append, "1") == 0) ? O_APPEND : O_TRUNC);
        int fd = open(stderr_path, flags, 0666);
        if (fd >= 0) {
            dup2(fd, STDERR_FILENO);
            close(fd);
        }
    } else if (stdout_path && *stdout_path && stderr_append && strcmp(stderr_append, "1") == 0) {
        dup2(STDOUT_FILENO, STDERR_FILENO);
    }
}

static void initSymbolSystemClike(void) {
    globalSymbols = createHashTable();
    constGlobalSymbols = createHashTable();
    procedure_table = createHashTable();
    insertStandardStreamSymbols();
    current_procedure_table = procedure_table;
}

static PSCAL_THREAD_LOCAL VM *g_sigint_vm = NULL;

static void clikeHandleSigint(int signo) {
    (void)signo;
    if (g_sigint_vm) {
        g_sigint_vm->abort_requested = true;
        g_sigint_vm->exit_requested = true;
        g_sigint_vm->ended_by_interrupt = true;
    }
}

static void clikeInstallSigint(void) {
#if defined(PSCAL_TARGET_IOS)
    /* The shell owns SIGINT centrally on iOS: it stays BLOCKED on every thread
     * and a foreground Ctrl-C is consumed by the tool-runner (sigwait catcher
     * -> SIGUSR1 worker poke -> siglongjmp; plus the VM abort flag this VM
     * polls). Unblocking SIGINT or installing a competing per-frontend handler
     * here reopened the race that left SIGINT at SIG_DFL and killed the whole
     * shell, so this is a deliberate no-op. */
    (void)clikeHandleSigint;
#else
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigprocmask(SIG_UNBLOCK, &set, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = clikeHandleSigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
#endif
}

static const char *CLIKE_USAGE =
    "Usage: clike <options> <source.cl> [program_parameters...]\n"
    "   Options:\n"
    "     -v                          Display version.\n"
    "     --dump-ast-json             Dump AST to JSON and exit.\n"
    "     --dump-bytecode             Dump compiled bytecode before execution.\n"
    "     --dump-bytecode-only        Dump compiled bytecode and exit (no execution).\n"
    "     --emit-bytecode <out.pbc>   Compile to a bytecode file for pscalvm and exit (no execution).\n"
    "     --bundle [-o <out>]         Write the program as one executable (this frontend plus its bytecode)\n"
    "                                 instead of running it; <out> defaults to the source name without extension.\n"
    "     --build [-o <out>]          As --bundle, and the program translated to C and compiled with the system\n"
    "                                 C compiler goes in too; the executable runs that, with no compiler needed.\n"
    "     --explore=FILE              Write every step of the compile to FILE as JSON (tokens, trees,\n"
    "                                 bytecode; \"-\" for standard output) and exit (no execution).\n"
    "     --step=FILE                 Write the VM's state to FILE as JSON before each instruction it stops at.\n"
    "     --step-from=FILE            Take how far to go next from FILE: step, line, over, out, run, ...\n"
    "     --dump-ext-builtins         List extended builtin inventory and exit.\n"
    "     --no-cache                  Compile fresh; neither read nor write cached bytecode.\n"
    "     --native                    Translate the program to C, compile it with the system C compiler\n"
    "                                 (cached in ~/.pscal/native_cache) and run that; the VM if it fails.\n"
    "     -O0                         Turn off compiler and VM optimizations (debugging, A/B timing); implies --no-cache.\n"
    "     --prune-cache               Remove cached bytecode whose source file is gone, then exit.\n"
    "     --verbose                 Print compilation/cache status messages.\n"
    "     --vm-trace-head=N           Trace first N VM instructions (also enabled by 'trace on' in source).\n"
    "\n"
    "   Thread helpers registered by the REPL/front end:\n"
    "     thread_spawn_named(target, name, ...)  Launch allow-listed builtin on worker thread.\n"
    "     thread_pool_submit(target, name, ...) Queue work on the shared pool without blocking the caller.\n"
    "     thread_pause/resume/cancel(handle)    Mirror the VM control operations; return 1 on success.\n"
    "     thread_get_status(handle, drop)       Fetch success flags (pass non-zero drop to free the slot).\n"
    "     thread_stats()                        Array describing active worker slots for dashboards/metrics.\n";

static const char *const kClikeCompilerId = "clike";

// For --explore: the tokens, which the parser takes as it goes, and CLike's own tree.
static void exploreTokens(const char *source) {
    ClikeLexer lexer;
    clikeInitLexer(&lexer, source);
    pscalExploreTokensBegin();
    for (ClikeToken token = clikeNextToken(&lexer); token.type != CLIKE_TOKEN_EOF; token = clikeNextToken(&lexer)) {
        const char *kind = clikeTokenTypeToString(token.type);
        // A literal's lexeme starts after its quote.
        int at = (int)(token.lexeme - source);
        if (token.type == CLIKE_TOKEN_STRING || token.type == CLIKE_TOKEN_CHAR_LITERAL) at--;
        pscalExploreToken(token.line, token.column, at, lexer.pos - at, strncmp(kind, "TOKEN_", 6) == 0 ? kind + 6 : kind);
    }
    pscalExploreTokensEnd();
}

/* Whether its token is what the node is about, and not only where it starts. */
static bool exploreHasText(const ASTNodeClike *node) {
    switch (node->type) {
        case TCAST_PROGRAM: case TCAST_COMPOUND: case TCAST_IF: case TCAST_WHILE: case TCAST_FOR: case TCAST_DO_WHILE:
        case TCAST_SWITCH: case TCAST_BREAK: case TCAST_CONTINUE: case TCAST_RETURN: case TCAST_EXPR_STMT:
            return false;
        case TCAST_PARAM: return node->left || node->right; // not the list of them
        default: return node->token.length > 0;
    }
}

static void exploreNode(const ASTNodeClike *node, const char *role) {
    if (!node) return;
    const char *type = node->is_array ? "ARRAY"
        : node->var_type == TYPE_UNKNOWN || node->var_type == TYPE_VOID ? NULL : varTypeToString(node->var_type);
    const char *text = exploreHasText(node) ? node->token.lexeme : NULL;
    size_t length = text ? (size_t)node->token.length : 0;
    char folded[64];
    if (!text && node->type == TCAST_NUMBER) { // the optimizer's, with a value and no spelling
        bool real = node->var_type == TYPE_FLOAT || node->var_type == TYPE_DOUBLE || node->var_type == TYPE_LONG_DOUBLE;
        length = (size_t)(real ? snprintf(folded, sizeof(folded), "%g", node->token.float_val)
                               : snprintf(folded, sizeof(folded), "%lld", node->token.int_val));
        text = folded;
    }
    pscalExploreNodeBegin(clikeNodeTypeToString(node->type), role, node->token.line, node->token.column, text, length, type);
    exploreNode(node->left, "left");
    exploreNode(node->right, "right");
    exploreNode(node->third, "third");
    for (int i = 0; node->array_dim_exprs && i < node->dim_count; i++) exploreNode(node->array_dim_exprs[i], "dimension");
    for (int i = 0; i < node->child_count; i++) exploreNode(node->children[i], NULL);
    pscalExploreNodeEnd();
}

static void exploreTree(const char *stage, const ASTNodeClike *root) {
    if (!pscalExploreActive()) return;
    pscalExploreTreeBegin(stage);
    exploreNode(root, NULL);
    pscalExploreTreeEnd();
}

static void freeImportPaths(char **paths, int count) {
    if (!paths) return;
    for (int i = 0; i < count; ++i) free(paths[i]);
    free(paths);
}

int clike_main(int argc, char **argv) {
    /* Ensure a clean slate when clike is run in-process multiple times. */
    clikeInvalidateGlobalState();

    clikeApplyBgRedirectionFromEnv();
    FrontendKind previousKind = frontendPushKind(FRONTEND_KIND_CLIKE);
    gPscalOptDisabled = false;
#define CLIKE_RETURN(value)            \
    do {                               \
        int __clike_rc = (value);      \
        pscalExploreClose(__clike_rc == EXIT_SUCCESS); \
        frontendPopKind(previousKind); \
        return __clike_rc;             \
    } while (0)
    clike_error_count = 0;
    clike_warning_count = 0;
    // Keep terminal untouched for clike: no raw mode or color push
    int dump_ast_json_flag = 0;
    int dump_bytecode_flag = 0;
    int dump_bytecode_only_flag = 0;
    const char *emit_bytecode_path = NULL;
    const char *explore_out = NULL;
    pscalStepReset();
    int bundle_flag = 0;
    const char *bundle_out = NULL;
    char *bundle_default_out = NULL;
    int dump_ext_builtins_flag = 0;
    int vm_trace_head = 0;
    int no_cache_flag = 0;
    int prune_cache_flag = 0;
    int verbose_flag = 0;
    int native_flag = 0;
    int build_flag = 0;
    const char *path = NULL;
    int clike_params_start = 0;

    if (argc == 1) {
        fprintf(stderr, "%s\n", CLIKE_USAGE);
        CLIKE_RETURN(EXIT_FAILURE);
    }

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("%s", CLIKE_USAGE);
            CLIKE_RETURN(vmExitWithCleanup(EXIT_SUCCESS));
        } else if (strcmp(argv[i], "-v") == 0) {
            printf("Clike Compiler Version: %s (latest tag: %s)\n",
                   pscal_program_version_string(), pscal_git_tag_string());
            CLIKE_RETURN(vmExitWithCleanup(EXIT_SUCCESS));
        } else if (strcmp(argv[i], "--dump-ast-json") == 0) {
            dump_ast_json_flag = 1;
        } else if (strcmp(argv[i], "--dump-bytecode") == 0) {
            dump_bytecode_flag = 1;
        } else if (strcmp(argv[i], "--dump-bytecode-only") == 0) {
            dump_bytecode_flag = 1;
            dump_bytecode_only_flag = 1;
        } else if (strcmp(argv[i], "--emit-bytecode") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "--emit-bytecode requires an output path\n%s\n", CLIKE_USAGE);
                CLIKE_RETURN(EXIT_FAILURE);
            }
            emit_bytecode_path = argv[++i];
        } else if (strcmp(argv[i], "--bundle") == 0) {
            bundle_flag = 1;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            bundle_out = argv[++i];
        } else if (strncmp(argv[i], "--explore=", 10) == 0) {
            explore_out = argv[i] + 10;
            no_cache_flag = 1;
        } else if (pscalStepOption(argv[i])) {
            no_cache_flag = 1;
        } else if (strcmp(argv[i], "--dump-ext-builtins") == 0) {
            dump_ext_builtins_flag = 1;
        } else if (strcmp(argv[i], "--prune-cache") == 0) {
            prune_cache_flag = 1;
        } else if (strcmp(argv[i], "--no-cache") == 0) {
            no_cache_flag = 1;
        } else if (strcmp(argv[i], "-O0") == 0) {
            // Cached bytecode may come from an optimizing compile.
            gPscalOptDisabled = true;
            no_cache_flag = 1;
        } else if (strcmp(argv[i], "-O") == 0 || strcmp(argv[i], "-O1") == 0) {
            gPscalOptDisabled = false;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose_flag = 1;
        } else if (strcmp(argv[i], "--native") == 0) {
            native_flag = 1;
        } else if (strcmp(argv[i], "--build") == 0) {
            bundle_flag = 1;
            build_flag = 1;
        } else if (strncmp(argv[i], "--vm-trace-head=", 16) == 0) {
            vm_trace_head = atoi(argv[i] + 16);
        } else if (pscalFxIsCliFlag(argv[i])) {
            const char *fx_value = (i + 1 < argc) ? argv[i + 1] : NULL;
            if (!pscalFxHandleCliFlag(argv[i], fx_value)) {
                CLIKE_RETURN(EXIT_FAILURE);
            }
            i++;
        } else if (pscalExtIsCliFlag(argv[i])) {
            const char *ext_value = (i + 1 < argc) ? argv[i + 1] : NULL;
            if (!pscalExtHandleCliFlag(argv[i], ext_value)) {
                CLIKE_RETURN(EXIT_FAILURE);
            }
            i++;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Unknown option: %s\n%s\n", argv[i], CLIKE_USAGE);
            CLIKE_RETURN(EXIT_FAILURE);
        } else {
            path = argv[i];
            clike_params_start = i + 1;
            break;
        }
    }

    if (dump_ext_builtins_flag) {
        registerExtendedBuiltins();
        extBuiltinDumpInventory(stdout);
        CLIKE_RETURN(vmExitWithCleanup(EXIT_SUCCESS));
    }

    if (prune_cache_flag) {
        CLIKE_RETURN(vmExitWithCleanup(pruneBytecodeCache(stdout, verbose_flag)));
    }

    if (!path) {
        fprintf(stderr, "Error: No source file specified.\n%s\n", CLIKE_USAGE);
        CLIKE_RETURN(EXIT_FAILURE);
    }

    if (bundle_out && !bundle_flag) {
        fprintf(stderr, "Error: -o names the output of --bundle or --build.\n");
        CLIKE_RETURN(EXIT_FAILURE);
    }
    if (bundle_flag) {
        if (!pscalBundleTrailingArgs("clike", argc, argv, clike_params_start, &bundle_out)) {
            CLIKE_RETURN(EXIT_FAILURE);
        }
        clike_params_start = argc;
        if (!bundle_out) {
            bundle_default_out = pscalBundleDefaultOutput(path);
            bundle_out = bundle_default_out;
        }
    }

    FILE *f = fopen(path, "rb");
    if (!f) { perror("open"); CLIKE_RETURN(EXIT_FAILURE); }
    fseek(f, 0, SEEK_END); long len = ftell(f); rewind(f);
    char *src = (char*)malloc(len + 1);
    if (!src) { fclose(f); CLIKE_RETURN(EXIT_FAILURE); }
    size_t bytes_read = fread(src,1,len,f);
    if (bytes_read != (size_t)len) {
        fprintf(stderr, "Error reading source file '%s'\n", path);
        free(src);
        fclose(f);
        CLIKE_RETURN(EXIT_FAILURE);
    }
    src[len]='\0'; fclose(f);

    const char *defines[1];
    int define_count = 0;
#ifdef SDL
    defines[define_count++] = "SDL_ENABLED";
#endif
    char *pre_src = clikePreprocess(src, path, defines, define_count);

    if (explore_out) {
        if (!pscalExploreOpen(explore_out, "clike", path, pre_src ? pre_src : src)) {
            free(pre_src);
            free(src);
            CLIKE_RETURN(EXIT_FAILURE);
        }
        exploreTokens(pre_src ? pre_src : src);
    }

    ParserClike parser; initParserClike(&parser, pre_src ? pre_src : src);
    ASTNodeClike *prog = parseProgramClike(&parser);
    freeParserClike(&parser);
    exploreTree("parsed", prog);

    if (!verifyASTClikeLinks(prog, NULL)) {
        fprintf(stderr, "AST verification failed after parsing.\n");
        freeASTClike(prog);
        clikeFreeStructs();
        free(src);
        CLIKE_RETURN(vmExitWithCleanup(EXIT_FAILURE));
    }

    if (dump_ast_json_flag) {
        fprintf(stderr, "--- Dumping AST to JSON (stdout) ---\n");
        dumpASTClikeJSON(prog, stdout);
        fprintf(stderr, "\n--- AST JSON Dump Complete (stderr print)---\n");
        freeASTClike(prog);
        clikeFreeStructs();
        free(src);
        CLIKE_RETURN(EXIT_SUCCESS);
    }

    if (clike_params_start < argc) {
        gParamCount = argc - clike_params_start;
        gParamValues = &argv[clike_params_start];
    }

    initSymbolSystemClike();
    clikeRegisterBuiltins();
    analyzeSemanticsClike(prog, path);
    exploreTree("checked", prog);

    if (!verifyASTClikeLinks(prog, NULL)) {
        fprintf(stderr, "AST verification failed after semantic analysis.\n");
        freeASTClike(prog);
        clikeFreeStructs();
        free(src);
        clikeResetSymbolState();
        CLIKE_RETURN(EXIT_FAILURE);
    }

    if (clike_warning_count > 0) {
        fprintf(stderr, "Compilation finished with %d warning(s).\n", clike_warning_count);
    }
    if (clike_error_count > 0) {
        fprintf(stderr, "Compilation halted with %d error(s).\n", clike_error_count);
        freeASTClike(prog);
        clikeFreeStructs();
        free(src);
        clikeResetSymbolState();
        CLIKE_RETURN(clike_error_count > 255 ? 255 : clike_error_count);
    }
    prog = optimizeClikeAST(prog);
    exploreTree("optimized", prog);

    if (!verifyASTClikeLinks(prog, NULL)) {
        fprintf(stderr, "AST verification failed after optimization.\n");
        freeASTClike(prog);
        clikeFreeStructs();
        free(src);
        clikeResetSymbolState();
        CLIKE_RETURN(EXIT_FAILURE);
    }

    // Kept for the save below: compiling can add to clike_imports, and the entry has to
    // name the same files this load compares.
    char **dep_paths = NULL;
    int dep_count = 0;
    if (clike_import_count > 0) {
        dep_paths = (char**)malloc(sizeof(char*) * clike_import_count);
        if (dep_paths) {
            dep_count = clike_import_count;
            for (int i = 0; i < dep_count; ++i) {
                dep_paths[i] = clikeResolveImportPath(clike_imports[i]);
                if (!dep_paths[i]) dep_paths[i] = strdup(clike_imports[i]);
            }
        }
    }
    BytecodeChunk chunk;
    initBytecodeChunk(&chunk);
    bool used_cache = false;
    const char* cache_miss_reason = NULL;  // else pscalCacheLastLoadError()
    // A cached chunk comes back already linked; an emitted file must be pre-link.
    bool skip_cache_load = no_cache_flag || emit_bytecode_path || bundle_out;
    if (!skip_cache_load) {
        used_cache = loadBytecodeFromCache(path, kClikeCompilerId, argv[0], (const char**)dep_paths, dep_count, &chunk);
    }
    if (used_cache) {
#if defined(__APPLE__)
#define PSCAL_STAT_SEC(st) ((st).st_mtimespec.tv_sec)
#else
#define PSCAL_STAT_SEC(st) ((st).st_mtim.tv_sec)
#endif
        char* cache_path = buildCachePath(path, kClikeCompilerId);
        struct stat cache_stat;
        if (!cache_path || stat(cache_path, &cache_stat) != 0) {
            if (cache_path) free(cache_path);
            freeBytecodeChunk(&chunk);
            initBytecodeChunk(&chunk);
            used_cache = false;
            cache_miss_reason = "the cache entry disappeared after loading";
        } else {
            for (int i = 0; i < clike_import_count && used_cache; ++i) {
                struct stat dep_stat;
                if (stat(clike_imports[i], &dep_stat) != 0 ||
                    PSCAL_STAT_SEC(cache_stat) <= PSCAL_STAT_SEC(dep_stat)) {
                    freeBytecodeChunk(&chunk);
                    initBytecodeChunk(&chunk);
                    used_cache = false;
                    cache_miss_reason = "an imported file is newer than the cache entry";
                    break;
                }
            }
            free(cache_path);
        }
#undef PSCAL_STAT_SEC
    }
    if (verbose_flag && !skip_cache_load && !used_cache) {
        fprintf(stderr, "Cache miss: %s\n", cache_miss_reason ? cache_miss_reason : pscalCacheLastLoadError());
    }
    AST *shared_ast = NULL;
    if (!used_cache) {
        /* Lower the CLike AST into the shared AST and drive the common
         * bytecode compiler, mirroring the Rea front end. */
        shared_ast = translateClikeToShared(prog);
        annotateTypes(shared_ast, NULL, shared_ast);
        pscalExploreTree("shared", shared_ast);
        if (!compileASTToBytecode(shared_ast, &chunk)) {
            fprintf(stderr, "Compilation failed with errors. Program not executed.\n");
            freeBytecodeChunk(&chunk);
            freeAST(shared_ast);
            freeASTClike(prog);
            clikeFreeStructs();
            free(src);
            if (pre_src) free(pre_src);
            clikeResetSymbolState();
            freeImportPaths(dep_paths, dep_count);
            CLIKE_RETURN(EXIT_FAILURE);
        }
        if (!no_cache_flag) {
            saveBytecodeToCacheWithDependencies(path, kClikeCompilerId, (const char**)dep_paths, dep_count, &chunk);
        }
        freeImportPaths(dep_paths, dep_count);
        dep_paths = NULL;
        // Written pre-link, like the cache: loadBytecodeFromFile() links once itself.
        if (emit_bytecode_path || bundle_out) {
            bool saved = true;
            if (emit_bytecode_path && !saveBytecodeToFile(emit_bytecode_path, path, &chunk)) {
                fprintf(stderr, "Failed to write bytecode to %s\n", emit_bytecode_path);
                saved = false;
            }
            if (bundle_out && !pscalBundleWrite(bundle_out, path, &chunk, NULL, 0)) {
                saved = false;
            } else if (bundle_out && build_flag) {
                /* --build: link as loading the bundle will, translate, compile, append. */
                char link_err[256], lib[4096 + 64];
                if (gPscalOptDisabled) {
                    fprintf(stderr, "--build: -O0 is not supported yet; use --bundle\n");
                    saved = false;
                } else if (!pscalLinkGlobalSlots(&chunk, link_err, sizeof(link_err))) {
                    fprintf(stderr, "--build: failed to link global slots: %s\n", link_err);
                    saved = false;
                } else {
                    saved = vmNativeBuildLibrary(&chunk, procedure_table, verbose_flag != 0, lib, sizeof(lib)) &&
                            pscalBundleAttachNative(bundle_out, lib);
                }
                if (!saved) unlink(bundle_out);
            }
            free(bundle_default_out);
            freeBytecodeChunk(&chunk);
            freeAST(shared_ast);
            freeASTClike(prog);
            clikeFreeStructs();
            free(src);
            if (pre_src) free(pre_src);
            clikeResetSymbolState();
            CLIKE_RETURN(saved ? EXIT_SUCCESS : EXIT_FAILURE);
        }
        // VM 2.0 Phase 2b (plan §5.7): link AFTER saving to cache, never
        // before -- see compiler.c's compileASTToBytecode() comment. Must
        // also run before the disassembly below.
        {
            char link_err[256];
            if (!pscalLinkGlobalSlots(&chunk, link_err, sizeof(link_err))) {
                fprintf(stderr, "Compiler error: failed to link global slots: %s\n", link_err);
                CLIKE_RETURN(EXIT_FAILURE);
            }
        }
        if (verbose_flag) {
            fprintf(stderr, "Compilation successful. Bytecode size: %d bytes, Constants: %d\n",
                    chunk.count, chunk.constants_count);
        }
        if (dump_bytecode_flag) {
            fprintf(stderr, "--- Compiling Main Program AST to Bytecode ---\n");
            const char* disasm_name = path ? bytecodeDisplayNameForPath(path) : "CompiledChunk";
            disassembleBytecodeChunk(&chunk, disasm_name, procedure_table);
            if (!dump_bytecode_only_flag) {
                fprintf(stderr, "\n--- executing Program with VM ---\n");
            }
        }
    } else {
        freeImportPaths(dep_paths, dep_count);
        if (verbose_flag) {
            fprintf(stderr, "Loaded cached bytecode. Bytecode size: %d bytes, Constants: %d\n",
                    chunk.count, chunk.constants_count);
        }
        if (dump_bytecode_flag) {
            const char* disasm_name = path ? bytecodeDisplayNameForPath(path) : "CompiledChunk";
            disassembleBytecodeChunk(&chunk, disasm_name, procedure_table);
            if (!dump_bytecode_only_flag) {
                fprintf(stderr, "\n--- executing Program with VM (cached) ---\n");
            }
        }
    }

    if (pscalExploreActive()) {
        pscalExploreCode(&chunk, procedure_table);
        dump_bytecode_only_flag = 1;
    }
    if (dump_bytecode_only_flag) {
        // Cleanup and exit without executing
        freeBytecodeChunk(&chunk);
        freeAST(shared_ast);
        freeASTClike(prog);
        clikeFreeStructs();
        free(src);
        if (pre_src) free(pre_src);
        clikeResetSymbolState();
        CLIKE_RETURN(EXIT_SUCCESS);
    }

    clikeInstallSigint();
    VM vm; initVM(&vm);
    // Inline trace toggle via comment: /* trace on */ or // trace on
    if (vm_trace_head > 0) {
        vm.trace_head_instructions = vm_trace_head;
    } else if ((pre_src && strstr(pre_src, "trace on")) || (src && strstr(src, "trace on"))) {
        vm.trace_head_instructions = 16;
    }
    bool step_ready = pscalStepAttach(&vm);
    g_sigint_vm = &vm;
    if (native_flag && !gPscalOptDisabled && vm.trace_head_instructions <= 0) {
        vmNativePrepare(&chunk, procedure_table, verbose_flag != 0);
    }
    InterpretResult result = !step_ready ? INTERPRET_COMPILE_ERROR :
        interpretBytecode(&vm, &chunk, globalSymbols, constGlobalSymbols, procedure_table, 0);
    g_sigint_vm = NULL;
    bool interrupted = vmRunWasInterrupted(&vm);   // Ctrl-C, not an error; on a host the run halts OK
    freeVM(&vm);
    freeBytecodeChunk(&chunk);
    freeAST(shared_ast);
    freeASTClike(prog);
    clikeFreeStructs();
    free(src);
    if (pre_src) free(pre_src);
    clikeResetSymbolState();
    CLIKE_RETURN(interrupted ? 128 + SIGINT : (result == INTERPRET_OK ? EXIT_SUCCESS : EXIT_FAILURE));
}
#undef CLIKE_RETURN

#ifndef PSCAL_NO_CLI_ENTRYPOINTS
/* This executable is a bundle (core/bundle.h): run the program it carries,
 * with every word after argv[0] its argument. */
static int clikeRunBundle(PscalBundle *bundle, int argc, char **argv) {
    clikeApplyBgRedirectionFromEnv();
    FrontendKind previousKind = frontendPushKind(FRONTEND_KIND_CLIKE);
    gParamCount = argc > 1 ? argc - 1 : 0;
    gParamValues = argc > 1 ? &argv[1] : NULL;
    initSymbolSystemClike();
    clikeRegisterBuiltins();

    BytecodeChunk chunk;
    initBytecodeChunk(&chunk);
    int status = EXIT_FAILURE;
    if (pscalBundleLoadChunk(bundle, &chunk)) {
        if (bundle->native_size > 0) {
            char err[512];
            if (!vmNativeAttachEmbedded(&chunk, bundle->native_data, bundle->native_size, err, sizeof(err))) {
                fprintf(stderr, "%s: %s; running in the VM.\n", argv[0], err);
            }
        }
        clikeInstallSigint();
        VM vm;
        initVM(&vm);
        g_sigint_vm = &vm;
        InterpretResult result = interpretBytecode(&vm, &chunk, globalSymbols, constGlobalSymbols, procedure_table, 0);
        g_sigint_vm = NULL;
        bool interrupted = vmRunWasInterrupted(&vm);
        freeVM(&vm);
        status = interrupted ? 128 + SIGINT : (result == INTERPRET_OK ? EXIT_SUCCESS : EXIT_FAILURE);
    }
    freeBytecodeChunk(&chunk);
    pscalBundleFree(bundle);
    clikeResetSymbolState();
    frontendPopKind(previousKind);
    return vmExitWithCleanup(status);
}

int main(int argc, char **argv) {
    PscalBundle bundle;
    int bundled = pscalBundleOpenSelf(FRONTEND_KIND_CLIKE, &bundle);
    if (bundled < 0) return EXIT_FAILURE;
    if (bundled > 0) return clikeRunBundle(&bundle, argc, argv);
    return clike_main(argc, argv);
}
#endif
