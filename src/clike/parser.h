#ifndef CLIKE_PARSER_H
#define CLIKE_PARSER_H

#include "clike/lexer.h"
#include "clike/ast.h"
#include "core/globals.h"

typedef struct {
    ClikeLexer lexer;
    ClikeToken current;
    ClikeToken next;
    bool failed;            // A syntax error was found and printed: the tree is not complete
    int long_string;        // The line of the string just passed if it runs over a line end, or 0
    ASTNodeClike *program;  // The tree being built; a struct defined inside a function goes here too
} ParserClike;

void initParserClike(ParserClike *parser, const char *source);
void freeParserClike(ParserClike *parser);
// The tree points into the source, which has to outlive it. The first syntax error ends the parse.
ASTNodeClike* parseProgramClike(ParserClike *parser);

// The struct called `name`; with `create`, one without a definition when there is none yet.
ClikeStruct *clikeStructByName(const char *name, int length, bool create);
ClikeStruct *clikeStructList(void);
struct AST *clikeLookupStruct(const char *name);
void clikeFreeStructs(void);

VarType clikeTokenTypeToVarType(ClikeTokenType t);

#endif
