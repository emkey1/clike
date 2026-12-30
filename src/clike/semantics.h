#ifndef CLIKE_SEMANTICS_H
#define CLIKE_SEMANTICS_H

#include "clike/ast.h"

/* Reads the file that `import` names, for the parser: its types count from there on. `importer` is the
 * file the import stands in. */
void clikeLoadImport(const ASTNodeClike *import, const char *importer);
/* Checks the program and what it imports: every expression gets its C type (ctype), every name its
 * declaration (decl), and problems are printed and counted in clike_error_count. The imported trees
 * stay until clikeResetSemanticsState. */
void analyzeSemanticsClike(ASTNodeClike *program);
void clikeResetSemanticsState(void);

/* The variables that are static inside a function. */
int clikeStaticCount(void);
ASTNodeClike *clikeStatic(int index);
/* Whether the program calls malloc or one like it. */
bool clikeAllocates(void);
/* Whether main has the parameters (int argc, char **argv). */
bool clikeStartsWithArguments(void);

/* The imported files, each after the ones it imports itself, then the parts of C's library that the
 * program uses. Those have no path. */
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
bool clikeIsVoidPointer(const ClikeType *type);
long long clikeSizeOf(const ClikeType *type);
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
