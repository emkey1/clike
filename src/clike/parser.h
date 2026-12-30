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
    const char *path;       // The file, for what it imports; NULL when there is none
    ASTNodeClike *program;  // The tree being built; a struct defined inside a function goes here too
    ASTNodeClike *into;     // What the declaration being read belongs to: the program or a block
    bool uses_goto;         // The function being read has a goto
    ClikeToken function;    // The name of the function being read, or length 0
} ParserClike;

// `path` has to outlive the parser.
void initParserClike(ParserClike *parser, const char *source, const char *path);
void freeParserClike(ParserClike *parser);
// The tree points into the source, which has to outlive it. The first syntax error ends the parse. What the source
// imports is read on the way (clikeLoadImport).
ASTNodeClike* parseProgramClike(ParserClike *parser);

// The struct called `name`; with `create`, one without a definition when there is none yet.
ClikeStruct *clikeStructByName(const char *name, int length, bool create);
ClikeStruct *clikeStructList(void);
struct AST *clikeLookupStruct(const char *name);
void clikeFreeStructs(void);
// Whether a program names C's FILE: its fopen then gives NULL for a file that can't be opened.
bool clikeUsesCFiles(void);
/* Forgets what the names read so far stand for (typedefs and the names that hide them). */
void clikeForgetNames(void);

VarType clikeTokenTypeToVarType(ClikeTokenType t);

#endif
