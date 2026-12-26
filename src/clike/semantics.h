#ifndef CLIKE_SEMANTICS_H
#define CLIKE_SEMANTICS_H

#include "clike/ast.h"

/* Loads the files the program imports, then checks all of it: every expression gets its C type
 * (ctype), every name its declaration (decl), and problems are printed and counted in
 * clike_error_count. The imported trees stay until clikeResetSemanticsState. */
void analyzeSemanticsClike(ASTNodeClike *program, const char *current_path);
void clikeResetSemanticsState(void);

/* The imported files, each after the ones it imports itself. */
int clikeModuleCount(void);
const char *clikeModulePath(int index);
ASTNodeClike *clikeModuleTree(int index);

/* The whole number an expression stands for, when that is known before the program runs. */
bool clikeConstValue(const ASTNodeClike *node, long long *out);
/* `value` as a variable of the whole-number type `type` holds it. */
long long clikeWrapToType(long long value, VarType type);

bool clikeIsInt(const ClikeType *type);
bool clikeIsReal(const ClikeType *type);
bool clikeIsText(const ClikeType *type);
bool clikeIsPointer(const ClikeType *type);
bool clikeIsCharPointer(const ClikeType *type);
bool clikeIsCharArray(const ClikeType *type);
/* NULL, or a 0 where a pointer is wanted. */
bool clikeIsNull(const ASTNodeClike *node);
/* The type C computes `a op b` in. */
VarType clikeCommonType(VarType a, VarType b);
VarType clikePromotedType(VarType type);
/* The operator inside a compound assignment: + for += and ++. = for a plain one. */
ClikeTokenType clikeAssignOperator(ClikeTokenType assignment);
/* The type of `left op right`, whose operands are checked. */
ClikeType clikeOperatorType(ASTNodeClike *node, ClikeTokenType op);
bool clikeIsLvalue(const ASTNodeClike *node);

#endif
