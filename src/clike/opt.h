#ifndef CLIKE_OPT_H
#define CLIKE_OPT_H

#include "clike/ast.h"

/* Works out arithmetic on real constants, and replaces an `if` whose condition is known by the branch
 * it takes. (Whole-number constants need nothing here: translate.c asks clikeConstValue.) The tree has
 * to be checked first. Returns the node that takes the place of `node`, NULL if nothing is left. */
ASTNodeClike *optimizeClikeAST(ASTNodeClike *node);

#endif
