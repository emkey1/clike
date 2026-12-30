#ifndef CLIKE_LIBRARY_H
#define CLIKE_LIBRARY_H

#include <stdbool.h>
#include "core/types.h"

// What C's headers define and CLike knows without them: INT_MAX, M_PI, EOF and so on.
typedef struct {
    const char *name;
    VarType type;
    bool is_real;
    long long number;
    double real;
} ClikeConstant;

// NULL when there is none of that name. A program's own names come first.
const ClikeConstant *clikeKnownConstant(const char *name, int length);

// The source of a function of C's library that is written in CLike itself; NULL when it isn't one of those.
const char *clikeLibraryFunction(const char *name, int length);

// The one that calls main with the program's arguments.
#define CLIKE_START_FUNCTION "__start"

#endif
