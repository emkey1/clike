#ifndef CLIKE_TRANSLATE_H
#define CLIKE_TRANSLATE_H

#include "clike/ast.h"
#include "ast/ast.h"

/*
 * Turns a checked CLike program (and the files it imports) into the shared PSCAL AST, for the common
 * pipeline: annotateTypes(), then compileASTToBytecode(). The caller owns the AST_PROGRAM returned.
 * NULL, with a message counted in clike_error_count, when the program needs something the VM has no
 * way to do.
 */
AST *translateClikeToShared(ASTNodeClike *program);

/* Enters the program's structs in the VM's type table, which a program loaded from the bytecode cache
 * needs as well. Call it after the check. */
void clikeRegisterStructTypes(void);

void clikeResetTranslateState(void);

/* The program's function main, or NULL for a module. */
const ASTNodeClike *clikeFindMain(ASTNodeClike *program);

#endif /* CLIKE_TRANSLATE_H */
