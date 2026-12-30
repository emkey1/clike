#ifndef CLIKE_MACROS_H
#define CLIKE_MACROS_H

#include <stdbool.h>
#include <stddef.h>

// The macros of one file and what it includes: C's, with and without parameters, `#`, `##` and `...`.
typedef struct ClikeMacros ClikeMacros;

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} ClikeText;

void clikeTextAdd(ClikeText *to, const char *text, size_t length);

// `path` is the program's own file, for __FILE__. NULL when out of memory.
ClikeMacros *clikeNewMacros(const char *path);
void clikeFreeMacros(ClikeMacros *macros);

// `text` is what follows #define: a name, perhaps parameters, perhaps a value. A mistake in it is printed
// and counted, like those of the functions below. `line` has its file in it (core/utils.h).
void clikeDefineMacro(ClikeMacros *macros, const char *text, int line);
void clikeForgetMacro(ClikeMacros *macros, const char *name);
bool clikeIsDefined(const ClikeMacros *macros, const char *name);
const char **clikeMacroNames(const ClikeMacros *macros, int *count);

// Adds `text`, which starts at `line`, to `out` with its macros replaced. Where the text of the file and of
// `out` part, a mark tells the place. With `in_comment` the text starts inside a comment.
void clikeExpandMacros(ClikeMacros *macros, const char *text, size_t length, int line, bool in_comment, ClikeText *out);

// The condition of an #if.
bool clikeConditionIsTrue(ClikeMacros *macros, const char *text, int line);

#endif
