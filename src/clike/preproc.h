#ifndef CLIKE_PREPROC_H
#define CLIKE_PREPROC_H

#include <stdbool.h>

// The source with its `#include "file"` lines replaced by the files, and the parts that the #ifdef
// family leaves out taken away. The caller frees it. NULL when out of memory; problems are printed and
// counted in clike_error_count. Marks in it say what comes from which file and line (core/utils.h); of the
// program's own file only `is_import` false is told, so that messages don't name it.
char* clikePreprocess(const char *source, const char *source_path, bool is_import);

// The files #include has read since the last reset, for the bytecode cache's key.
char **clikeIncludedFiles(int *count);
void clikeResetIncludedFiles(void);

#endif // CLIKE_PREPROC_H
