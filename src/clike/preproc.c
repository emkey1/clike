#include "clike/preproc.h"
#include "clike/errors.h"
#include "core/preproc.h"
#include "core/utils.h"
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common/path_virtualization.h"

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} StringBuilder;

static void sbEnsureCapacity(StringBuilder *sb, size_t extra) {
    if (!sb->data) {
        sb->capacity = extra + 1;
        sb->data = (char *)malloc(sb->capacity);
        sb->length = 0;
        return;
    }
    if (sb->length + extra + 1 <= sb->capacity) return;
    size_t new_cap = sb->capacity ? sb->capacity : 16;
    while (new_cap < sb->length + extra + 1) new_cap *= 2;
    char *resized = (char *)realloc(sb->data, new_cap);
    if (!resized) return;
    sb->data = resized;
    sb->capacity = new_cap;
}

static void sbAppend(StringBuilder *sb, const char *text, size_t len) {
    if (!text || len == 0) return;
    sbEnsureCapacity(sb, len);
    if (!sb->data) return;
    memcpy(sb->data + sb->length, text, len);
    sb->length += len;
}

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
    bool outer_active; // What is around the #ifdef is kept
    bool taken;        // One of its branches was
    bool seen_else;
    int line;
} Conditional;

typedef struct {
    StringBuilder out;
    const char **defines;
    int define_count;
    int define_capacity;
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

static int findDefine(const Preprocessor *pp, const char *name) {
    for (int i = 0; i < pp->define_count; i++) {
        if (strcmp(pp->defines[i], name) == 0) return i;
    }
    return -1;
}

static void addDefine(Preprocessor *pp, const char *name) {
    if (findDefine(pp, name) >= 0) return;
    if (pp->define_count == pp->define_capacity) {
        int capacity = pp->define_capacity ? pp->define_capacity * 2 : 8;
        const char **grown = (const char **)realloc(pp->defines, sizeof(char *) * (size_t)capacity);
        if (!grown) return;
        pp->defines = grown;
        pp->define_capacity = capacity;
    }
    char *copy = strdup(name);
    if (copy) pp->defines[pp->define_count++] = copy;
}

static void removeDefine(Preprocessor *pp, const char *name) {
    int i = findDefine(pp, name);
    if (i < 0) return;
    free((char *)pp->defines[i]);
    pp->defines[i] = pp->defines[--pp->define_count];
}

// What follows the directive's word on its line, without the blanks and the comment around it.
static char *directiveArgument(const char *start, const char *end) {
    while (start < end && isspace((unsigned char)*start)) start++;
    bool quoted = false;
    for (const char *c = start; c + 1 < end; c++) {
        if (*c == '"') quoted = !quoted;
        if (!quoted && c[0] == '/' && (c[1] == '/' || c[1] == '*')) {
            end = c;
            break;
        }
    }
    while (end > start && isspace((unsigned char)end[-1])) end--;
    size_t length = (size_t)(end - start);
    char *arg = (char *)malloc(length + 1);
    if (!arg) return NULL;
    memcpy(arg, start, length);
    arg[length] = '\0';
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
    sbAppend(&pp->out, mark, strlen(mark));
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
        if (pp->out.data[pp->out.length - 1] != '\n') sbAppend(&pp->out, "\n", 1); // so that no comment hides the mark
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

static void preprocessText(Preprocessor *pp, const char *source, const char *dir, const char *file, int depth) {
    Conditional stack[MAX_CONDITIONAL_DEPTH];
    int top = 0;
    bool active = true;
    Inside in = IN_CODE;
    int line = 0;

    for (const char *p = source; *p;) {
        const char *start = p;
        while (*p && *p != '\n') p++;
        const char *end = p;
        if (*p == '\n') p++;
        line++;

        const char *c = start;
        while (c < end && (*c == ' ' || *c == '\t')) c++;
        bool keep = active;
        Inside before = in;
        in = openAtEnd(start, end, before);
        if (in == IN_STRING && !active) in = IN_CODE; // Left out text may hold a lone quote
        if (before == IN_CODE && c < end && *c == '#') {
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
            if (strcmp(word, "ifdef") == 0 || strcmp(word, "ifndef") == 0) {
                keep = false;
                if (top == MAX_CONDITIONAL_DEPTH) {
                    preprocError(file, line, "too many #ifdefs inside one another", NULL);
                    free(arg);
                    return;
                }
                checkCondition(file, line, word, arg);
                bool holds = preprocConditionHolds(arg, pp->defines, pp->define_count) == (word[2] == 'd');
                stack[top++] = (Conditional){active, holds, false, line};
                active = active && holds;
            } else if (strcmp(word, "elif") == 0 || strcmp(word, "elseif") == 0 || strcmp(word, "else") == 0) {
                keep = false;
                Conditional *in = top > 0 ? &stack[top - 1] : NULL;
                if (!in || in->seen_else) {
                    preprocError(file, line, in ? "a second #else, or a branch after it: #" : "no #ifdef for this #", word);
                } else {
                    in->seen_else = strcmp(word, "else") == 0;
                    if (!in->seen_else) checkCondition(file, line, word, arg);
                    bool holds = !in->taken &&
                                 (in->seen_else || preprocConditionHolds(arg, pp->defines, pp->define_count));
                    active = in->outer_active && holds;
                    if (holds) in->taken = true;
                }
            } else if (strcmp(word, "endif") == 0) {
                keep = false;
                if (top > 0) active = stack[--top].outer_active;
                else preprocError(file, line, "no #ifdef for this #endif", NULL);
            } else if (active && strcmp(word, "include") == 0) {
                keep = false;
                includeFile(pp, arg, dir, file, line, depth);
            } else if (active && strcmp(word, "define") == 0 && isName(arg)) {
                keep = false; // A name alone, as include guards have it. With a value, the lexer refuses it.
                addDefine(pp, arg);
            } else if (active && strcmp(word, "undef") == 0 && isName(arg)) {
                keep = false;
                removeDefine(pp, arg);
            }
            free(arg);
        }
        if (keep) sbAppend(&pp->out, start, (size_t)(end - start));
        else if (active && before == IN_CODE && in == IN_COMMENT) sbAppend(&pp->out, "/*", 2);
        if (*end == '\n') sbAppend(&pp->out, "\n", 1);
    }
    if (top > 0) preprocError(file, stack[top - 1].line, "this #ifdef has no #endif", NULL);
}

char* clikePreprocess(const char *source, const char *source_path, bool is_import) {
    if (!source) return NULL;
    Preprocessor pp;
    memset(&pp, 0, sizeof(pp));
#ifdef SDL
    addDefine(&pp, "SDL_ENABLED");
#endif
    char *dir = duplicateDirname(source_path);
    const char *file = is_import ? source_path : NULL; // The program's own has no name in messages
    if (file) markPlace(&pp, file, 1);
    preprocessText(&pp, source, dir, file, 0);
    free(dir);
    for (int i = 0; i < pp.define_count; i++) free((char *)pp.defines[i]);
    free(pp.defines);
    sbEnsureCapacity(&pp.out, 1);
    if (!pp.out.data) return NULL;
    pp.out.data[pp.out.length] = '\0';
    return pp.out.data;
}
