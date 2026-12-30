#include "clike/preproc.h"
#include "clike/errors.h"
#include "clike/macros.h"
#include "core/preproc.h"
#include "core/utils.h"
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common/path_virtualization.h"

static char* joinPath(const char *dir, const char *file) {
    if (!file) return NULL;
    if (!dir || !*dir) return strdup(file);
    size_t dir_len = strlen(dir);
    size_t file_len = strlen(file);
    int needs_sep = !(dir_len > 0 && (dir[dir_len - 1] == '/' || dir[dir_len - 1] == '\\'));
    size_t total = dir_len + (needs_sep ? 1 : 0) + file_len;
    char *out = (char *)malloc(total + 1);
    if (!out) return NULL;
    memcpy(out, dir, dir_len);
    size_t pos = dir_len;
    if (needs_sep) out[pos++] = '/';
    memcpy(out + pos, file, file_len);
    out[total] = '\0';
    return out;
}

static char* duplicateDirname(const char *path) {
    if (!path) return NULL;
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *backslash = strrchr(path, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
    if (!slash) return strdup(".");
    size_t len = (size_t)(slash - path);
    if (len == 0) return strdup("/");
    char *dir = (char *)malloc(len + 1);
    if (!dir) return NULL;
    memcpy(dir, path, len);
    dir[len] = '\0';
    return dir;
}

#define MAX_INCLUDE_DEPTH 32
#define MAX_CONDITIONAL_DEPTH 64

typedef struct {
    const char *word;  // The directive that starts it
    bool outer_active; // What is around it is kept
    bool taken;        // One of its branches was
    bool seen_else;
    int line;
} Conditional;

typedef struct {
    ClikeText out;
    ClikeMacros *macros;
} Preprocessor;

static void preprocError(const char *file, int line, const char *message, const char *detail) {
    fprintf(stderr, "Preprocessor error at %s: %s%s\n", pscalPlaceName(pscalLineIn(file, line), 0), message, detail ? detail : "");
    clike_error_count++;
}

/* `#ifdef` with nothing to test, or too much. */
static void checkCondition(const char *file, int line, const char *directive, const char *arg) {
    char why[160];
    if (preprocConditionIsWrong(directive, arg, why, sizeof(why))) preprocError(file, line, why, NULL);
}

// What follows the directive's word on its line, without the blanks around it; a comment is one blank, and a
// line that ends in a backslash goes on in the next.
static char *directiveArgument(const char *start, const char *end) {
    char *arg = (char *)malloc((size_t)(end - start) + 1);
    if (!arg) return NULL;
    size_t length = 0;
    char quote = '\0';
    for (const char *c = start; c < end; c++) {
        char next = c + 1 < end ? c[1] : '\0';
        if (*c == '\\' && (next == '\n' || (next == '\r' && c + 2 < end && c[2] == '\n'))) {
            c += next == '\r' ? 2 : 1;
        } else if (quote) {
            if (*c == quote) quote = '\0';
            else if (*c == '\\' && next) arg[length++] = *c++;
            arg[length++] = *c;
        } else if (*c == '/' && next == '/') {
            break;
        } else if (*c == '/' && next == '*') {
            for (c += 2; c < end && !(*c == '*' && c + 1 < end && c[1] == '/'); c++) {}
            c++;
            arg[length++] = ' ';
        } else {
            if (*c == '"' || (*c == '\'' && memchr(c + 1, '\'', (size_t)(end - c - 1)))) quote = *c;
            if (length > 0 || !isspace((unsigned char)*c)) arg[length++] = *c;
        }
    }
    while (length > 0 && isspace((unsigned char)arg[length - 1])) length--;
    arg[length] = '\0';
    size_t blanks = strspn(arg, " \t");
    memmove(arg, arg + blanks, length - blanks + 1);
    return arg;
}

static bool isName(const char *text) {
    if (!isalpha((unsigned char)*text) && *text != '_') return false;
    while (isalnum((unsigned char)*text) || *text == '_') text++;
    return *text == '\0';
}

static PSCAL_THREAD_LOCAL char **included_files = NULL;
static PSCAL_THREAD_LOCAL int included_count = 0;

char **clikeIncludedFiles(int *count) {
    *count = included_count;
    return included_files;
}

void clikeResetIncludedFiles(void) {
    for (int i = 0; i < included_count; i++) free(included_files[i]);
    free(included_files);
    included_files = NULL;
    included_count = 0;
}

static void noteIncludedFile(const char *path) {
    for (int i = 0; i < included_count; i++) {
        if (strcmp(included_files[i], path) == 0) return;
    }
    char **grown = (char **)realloc(included_files, sizeof(char *) * (size_t)(included_count + 1));
    if (!grown) return;
    included_files = grown;
    char *copy = strdup(path);
    if (copy) included_files[included_count++] = copy;
}

static void preprocessText(Preprocessor *pp, const char *source, const char *dir, const char *file, int depth);

static void markPlace(Preprocessor *pp, const char *file, int line) {
    char mark[PSCAL_PLACE_MARK_SIZE];
    pscalPlaceMark(mark, pscalLineIn(file, line), 1);
    clikeTextAdd(&pp->out, mark, strlen(mark));
}

static void includeFile(Preprocessor *pp, const char *arg, const char *dir, const char *file, int line, int depth) {
    size_t length = strlen(arg);
    if (length >= 2 && arg[0] == '<' && arg[length - 1] == '>') return; // The builtins need no header
    if (length < 3 || arg[0] != '"' || arg[length - 1] != '"') {
        preprocError(file, line, "#include needs \"file\" or <file>", NULL);
        return;
    }
    if (depth >= MAX_INCLUDE_DEPTH) {
        preprocError(file, line, "the files include one another without an end: ", arg);
        return;
    }
    char *name = strdup(arg + 1);
    if (!name) return;
    name[length - 2] = '\0';
    char *full = name[0] == '/' ? strdup(name) : joinPath(dir ? dir : ".", name);
    char *text = full ? pscalReadTextFile(full, NULL) : NULL;
    if (!text) {
        const char *why = strerror(errno);
        fprintf(stderr, "Preprocessor error at %s: could not open '%s': %s\n", pscalPlaceName(pscalLineIn(file, line), 0),
                full ? full : name, why);
        clike_error_count++;
    } else {
        noteIncludedFile(full);
        char *inner_dir = duplicateDirname(full);
        markPlace(pp, full, 1);
        preprocessText(pp, text, inner_dir ? inner_dir : dir, full, depth + 1);
        if (pp->out.data[pp->out.length - 1] != '\n') clikeTextAdd(&pp->out, "\n", 1); // so that no comment hides the mark
        markPlace(pp, file, line);
        free(inner_dir);
    }
    free(text);
    free(full);
    free(name);
}

typedef enum { IN_CODE, IN_COMMENT, IN_STRING } Inside;

// What a line that starts inside `in` leaves open for the next one, which is no directive then.
static Inside openAtEnd(const char *c, const char *end, Inside in) {
    for (; c < end; c++) {
        char next = c + 1 < end ? c[1] : '\0';
        if (in == IN_COMMENT) {
            if (*c == '*' && next == '/') {
                in = IN_CODE;
                c++;
            }
        } else if (in == IN_STRING) {
            if (*c == '\\') c++;
            else if (*c == '"') in = IN_CODE;
        } else if (*c == '/' && next == '/') {
            break;
        } else if (*c == '/' && next == '*') {
            in = IN_COMMENT;
            c++;
        } else if (*c == '"') {
            in = IN_STRING;
        } else if (*c == '\'') {
            const char *close = c + 1; // A character constant ends on its line
            while (close < end && *close != '\'') close += *close == '\\' ? 2 : 1;
            if (close < end) c = close;
        }
    }
    return in;
}

static bool conditionHolds(const Preprocessor *pp, const char *arg) {
    int count;
    const char **names = clikeMacroNames(pp->macros, &count);
    return preprocConditionHolds(arg, names, count) || (isName(arg) && clikeIsDefined(pp->macros, arg));
}

// An #elif belongs to an #if, whose condition C knows, or to an #ifdef, which goes on with names.
static bool branchHolds(Preprocessor *pp, const char *first, const char *word, const char *arg, const char *file, int line) {
    bool expression = strcmp(first, "if") == 0 || strpbrk(arg, "()!<>=&|+-*/%~?") || isdigit((unsigned char)arg[0]);
    if (expression) return clikeConditionIsTrue(pp->macros, arg, pscalLineIn(file, line));
    checkCondition(file, line, word, arg);
    return conditionHolds(pp, arg);
}

// Lines of the program without a directive between them, for the macros in them to be replaced at once: a call may
// go over several.
typedef struct {
    const char *start;
    const char *end;
    int line;
    bool in_comment;
} Stretch;

static void endStretch(Preprocessor *pp, Stretch *stretch, const char *file) {
    if (stretch->start) {
        clikeExpandMacros(pp->macros, stretch->start, (size_t)(stretch->end - stretch->start), pscalLineIn(file, stretch->line),
                          stretch->in_comment, &pp->out);
    }
    stretch->start = NULL;
}

static bool endsInBackslash(const char *start, const char *end) {
    if (end > start && end[-1] == '\r') end--;
    return end > start && end[-1] == '\\';
}

static void preprocessText(Preprocessor *pp, const char *source, const char *dir, const char *file, int depth) {
    Conditional stack[MAX_CONDITIONAL_DEPTH];
    int top = 0;
    bool active = true;
    Inside in = IN_CODE;
    int next_line = 1;
    Stretch stretch = {0};

    for (const char *p = source; *p;) {
        const char *start = p;
        while (*p && *p != '\n') p++;
        const char *end = p;
        if (*p == '\n') p++;
        int line = next_line++, lines = 1;

        const char *c = start;
        while (c < end && (*c == ' ' || *c == '\t')) c++;
        Inside before = in;
        if (before != IN_CODE || c == end || *c != '#') {
            in = openAtEnd(start, end, before);
            if (in == IN_STRING && !active) in = IN_CODE; // Left out text may hold a lone quote
            if (!active) {
                if (*end == '\n') clikeTextAdd(&pp->out, "\n", 1);
                continue;
            }
            if (!stretch.start) stretch = (Stretch){start, p, line, before == IN_COMMENT};
            stretch.end = p;
            continue;
        }

        endStretch(pp, &stretch, file);
        // It goes on behind a backslash, and where a comment does
        while ((in = openAtEnd(start, end, before)) == IN_COMMENT || endsInBackslash(start, end)) {
            if (!*p) break;
            while (*p && *p != '\n') p++;
            end = p;
            if (*p == '\n') p++;
            next_line++;
            lines++;
        }
        if (in == IN_STRING) in = IN_CODE;
        bool keep = active;
        c++;
        while (c < end && (*c == ' ' || *c == '\t')) c++;
        char word[16];
        size_t length = 0;
        while (c < end && isalpha((unsigned char)*c)) {
            if (length + 1 < sizeof(word)) word[length++] = *c;
            c++;
        }
        word[length] = '\0';
        char *arg = directiveArgument(c, end);
        if (!arg) return;
        if (strcmp(word, "ifdef") == 0 || strcmp(word, "ifndef") == 0 || strcmp(word, "if") == 0) {
            keep = false;
            const char *kind = strcmp(word, "if") == 0 ? "if" : "ifdef";
            if (top == MAX_CONDITIONAL_DEPTH) {
                preprocError(file, line, "too many #ifdefs inside one another", NULL);
                free(arg);
                return;
            }
            bool holds = false;
            if (strcmp(word, "if") != 0) {
                checkCondition(file, line, word, arg);
                holds = conditionHolds(pp, arg) == (word[2] == 'd');
            } else if (active) {
                holds = clikeConditionIsTrue(pp->macros, arg, pscalLineIn(file, line));
            }
            stack[top++] = (Conditional){kind, active, holds, false, line};
            active = active && holds;
        } else if (strcmp(word, "elif") == 0 || strcmp(word, "elseif") == 0 || strcmp(word, "else") == 0) {
            keep = false;
            Conditional *open = top > 0 ? &stack[top - 1] : NULL;
            if (!open || open->seen_else) {
                preprocError(file, line, open ? "a second #else, or a branch after it: #" : "no #if or #ifdef for this #", word);
            } else {
                open->seen_else = strcmp(word, "else") == 0;
                bool holds = open->outer_active && !open->taken &&
                             (open->seen_else || branchHolds(pp, open->word, word, arg, file, line));
                active = holds;
                if (holds) open->taken = true;
            }
        } else if (strcmp(word, "endif") == 0) {
            keep = false;
            if (top > 0) active = stack[--top].outer_active;
            else preprocError(file, line, "no #if or #ifdef for this #endif", NULL);
        } else if (active && strcmp(word, "include") == 0) {
            keep = false;
            includeFile(pp, arg, dir, file, line, depth);
        } else if (active && strcmp(word, "define") == 0) {
            keep = false;
            clikeDefineMacro(pp->macros, arg, pscalLineIn(file, line));
        } else if (active && strcmp(word, "undef") == 0) {
            keep = false;
            if (isName(arg)) clikeForgetMacro(pp->macros, arg);
            else preprocError(file, line, "#undef needs one name", NULL);
        }
        free(arg);
        if (keep) clikeTextAdd(&pp->out, start, (size_t)(end - start));
        else if (active && in == IN_COMMENT) clikeTextAdd(&pp->out, "/*", 2);
        if (*end == '\n') {
            for (int i = keep ? 1 : lines; i > 0; i--) clikeTextAdd(&pp->out, "\n", 1);
        }
    }
    endStretch(pp, &stretch, file);
    if (top > 0) preprocError(file, stack[top - 1].line, "this #", stack[top - 1].word[2] ? "ifdef has no #endif" : "if has no #endif");
}

char* clikePreprocess(const char *source, const char *source_path, bool is_import) {
    if (!source) return NULL;
    Preprocessor pp = {.macros = clikeNewMacros(source_path)};
    if (!pp.macros) return NULL;
#ifdef SDL
    clikeDefineMacro(pp.macros, "SDL_ENABLED 1", 1);
#endif
    char *dir = duplicateDirname(source_path);
    const char *file = is_import ? source_path : NULL; // The program's own has no name in messages
    if (file) markPlace(&pp, file, 1);
    preprocessText(&pp, source, dir, file, 0);
    free(dir);
    clikeFreeMacros(pp.macros);
    return pp.out.data ? pp.out.data : strdup("");
}
