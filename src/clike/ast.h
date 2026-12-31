#ifndef CLIKE_AST_H
#define CLIKE_AST_H

#include "clike/lexer.h"
#include "core/types.h"
#include "common/stack_guard.h"
#include <stdio.h>
#include <stdbool.h>

typedef enum {
    TCAST_PROGRAM,
    TCAST_VAR_DECL,
    TCAST_FUN_DECL,
    TCAST_PARAM,
    TCAST_COMPOUND,
    TCAST_IF,
    TCAST_WHILE,
    TCAST_FOR,
    TCAST_DO_WHILE,
    TCAST_SWITCH,
    TCAST_CASE,
    TCAST_BREAK,
    TCAST_CONTINUE,
    TCAST_RETURN,
    TCAST_EXPR_STMT,
    TCAST_ASSIGN,
    TCAST_BINOP,
    TCAST_UNOP,
    TCAST_TERNARY,
    TCAST_NUMBER,
    TCAST_STRING,
    TCAST_IDENTIFIER,
    TCAST_ARRAY_ACCESS,
    TCAST_MEMBER,
    TCAST_ADDR,
    TCAST_DEREF,
    TCAST_SIZEOF,
    TCAST_CALL,
    TCAST_STRUCT_DECL,
    TCAST_THREAD_SPAWN,
    TCAST_THREAD_JOIN,
    TCAST_CAST,        // left = operand, ctype = the type it is converted to
    TCAST_IMPORT,      // token = the path of an imported file
    TCAST_ENUM_CONST,  // A name of an enum: left = its value as written, or NULL for one more than the last
    TCAST_INIT_LIST,   // {1, 2, .x = 3}: what stands in it; checked, the assignments it comes to
    TCAST_DESIGNATED,  // .x[2] = value in such a list: children = the fields and indexes, left = the value
    TCAST_COMMA,       // left, right
    TCAST_GOTO,        // token = the label's name
    TCAST_LABEL        // token = its name, left = the statement behind it, if that belongs to it
} ASTNodeTypeClike;

#define CLIKE_MAX_DIMS 8
#define CLIKE_MAX_PARAMETERS 64

typedef struct ClikeStruct ClikeStruct;
typedef struct ClikeSignature ClikeSignature;

// A C type: a value, an array of values, a pointer to a value or to a whole array, or an array of
// pointers. A pointer to a function is a value, whose base is TYPE_INT64: the VM keeps its address so.
typedef struct ClikeType {
    VarType base;          // TYPE_UNKNOWN: not worked out yet
    ClikeStruct *record;   // base is TYPE_RECORD
    ClikeSignature *function; // A pointer to a function, or what base is of
    bool pointer;          // A pointer to base; with dims, an array of pointers
    int more;              // How many further '*' it has: 1 for int **p
    bool whole;            // A pointer to a whole array: &arr, or a parameter with two dimensions
    bool const_target;     // const char *p: what it points at is read only
    bool const_base;       // const char **p: what lies behind all the pointers is
    int dims;
    int dim[CLIKE_MAX_DIMS]; // 0: known only when the program runs
} ClikeType;

typedef struct ASTNodeClike {
    ASTNodeTypeClike type;
    ClikeToken token;       // For identifier or operator token
    VarType var_type;       // What the VM calls the type (clikeTypeVar of ctype)
    ClikeType ctype;        // Declared or worked out type
    struct ASTNodeClike *decl;      // The declaration an identifier, a field or a call names (not owned)
    struct ASTNodeClike **array_dim_exprs; // A declaration's dimensions as written; NULL for `[]`
    int dim_count;          // How many there are
    int is_const;           // Non-zero if this declaration is const-qualified
    bool value_before;      // x++: the assignment's value is what x held before
    int name_tag;           // Not 0: written name__c<tag> for the VM, which ignores case (semantics.c)
    bool is_static;         // A variable of a function that lives as long as the program
    bool is_extern;         // Declared here and made elsewhere: extern int x;
    bool initial;           // An assignment that gives a variable its first value, const or not
    bool uses_goto;         // A function with a goto in it
    bool hoisted;           // A variable that is made at the start of its function (semantics.c)
    bool checked;           // A function whose parameters' types are worked out (semantics.c)
    bool changed;           // A variable that is assigned to; a function whose address is used
    bool has_value;         // A const whose value the compiler knows
    long long value;
    char *text;             // A string's characters, its escapes done (owned; token.lexeme points here)
    struct ASTNodeClike *left;
    struct ASTNodeClike *right;
    struct ASTNodeClike *third; // else branch or additional pointer
    struct ASTNodeClike **children;
    int child_count;
    int child_capacity;
    int depth;              // Levels of tree from here down; kept by the setters
    struct ASTNodeClike *parent;
} ASTNodeClike;

struct AST;

// What a pointer to a function points to. There is one for each kind of function, so that pointers to them compare.
struct ClikeSignature {
    ClikeType result;
    bool open;              // int f(): the parameters are not known
    int count;
    ClikeType *parameters;
    struct ClikeSignature *next;
};

struct ClikeStruct {
    char *name;
    bool is_union;
    bool unnamed;           // struct {...} x; its name is made up
    bool met;               // It is known whether it is a struct or a union
    char *alias;            // typedef struct {...} alias;
    ASTNodeClike *decl;     // The TCAST_STRUCT_DECL, whose children are its fields; NULL until defined
    struct AST *record;     // The VM's record type (translate.c)
    bool checked;
    bool checking;
    int namesakes;          // How many older ones have its name but for the case, which the VM doesn't see
    int levels;             // How many structs it holds inside each other, itself included
    struct ClikeStruct *next;
};

ClikeType clikeScalar(VarType base);
ClikeType clikePointerTo(ClikeType target);
ClikeType clikeFunctionType(ClikeType result, const ClikeType *parameters, int count, bool open);
void clikeFreeSignatures(void);
bool clikeIsFunctionPointer(const ClikeType *type);
VarType clikeTypeVar(const ClikeType *type);
bool clikeSameType(const ClikeType *a, const ClikeType *b);
void clikeSetType(ASTNodeClike *node, ClikeType type);
// The type as a program would write it, for messages.
const char *clikeTypeName(const ClikeType *type, char *buffer, size_t size);

ASTNodeClike *newASTNodeClike(ASTNodeTypeClike type, ClikeToken token);
ASTNodeClike *cloneASTClike(ASTNodeClike *node);
void addChildClike(ASTNodeClike *parent, ASTNodeClike *child);
void setLeftClike(ASTNodeClike *parent, ASTNodeClike *child);
void setRightClike(ASTNodeClike *parent, ASTNodeClike *child);
void setThirdClike(ASTNodeClike *parent, ASTNodeClike *child);
// The setters keep a tree within pscalTreeDepthLimit() levels, as those of the VM's tree do
// (ast/ast.h): a child that would make it deeper is left out. True for a parsed tree that has more
// than half of that, or had a part left out: `at` is the token that is one level too deep.
bool clikeTooDeep(ASTNodeClike *root, ClikeToken *at);
void clikeForgetTooDeep(void);
// Asked first by every function that walks a tree by calling itself, as astNoRoomFor() is: true when
// this thread's stack has no room left to go into `node`. The code generator reports the line.
bool clikeHadNoRoomFor(const ASTNodeClike *node);
static inline bool clikeNoRoomFor(const ASTNodeClike *node) {
    return pscalStackLow() && clikeHadNoRoomFor(node);
}
bool verifyASTClikeLinks(ASTNodeClike *node, ASTNodeClike *expectedParent);
void freeASTClike(ASTNodeClike *node);
const char *clikeNodeTypeToString(ASTNodeTypeClike type);

// Threading helpers
ASTNodeClike *newThreadSpawnClike(ASTNodeClike *call);
ASTNodeClike *newThreadJoinClike(ASTNodeClike *expr);

#endif
