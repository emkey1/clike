#ifndef CLIKE_PREPROC_H
#define CLIKE_PREPROC_H

// The source with its `#include "file"` lines replaced by the files, and the parts that the #ifdef
// family leaves out taken away. The caller frees it. NULL when out of memory; problems are printed and
// counted in clike_error_count.
char* clikePreprocess(const char *source, const char *source_path);

// The files #include has read since the last reset, for the bytecode cache's key.
char **clikeIncludedFiles(int *count);
void clikeResetIncludedFiles(void);

#endif // CLIKE_PREPROC_H
