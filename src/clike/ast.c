#include "clike/ast.h"
#include "ast/ast.h"
#include "core/globals.h"
#include "core/utils.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

ASTNodeClike *newASTNodeClike(ASTNodeTypeClike type, ClikeToken token) {
    ASTNodeClike *node = (ASTNodeClike*)calloc(1, sizeof(ASTNodeClike));
    if (!node) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
    node->type = type;
    node->token = token;
    node->var_type = TYPE_UNKNOWN;
    node->ctype.base = TYPE_UNKNOWN;
    node->depth = 1;
    return node;
}

ClikeType clikeScalar(VarType base) {
    ClikeType type;
    memset(&type, 0, sizeof(type));
    type.base = base;
    return type;
}

ClikeType clikePointerTo(ClikeType target) {
    target.whole = target.dims > 0;
    if (target.whole) return target;
    if (target.pointer) {
        if (target.more == 0) target.const_base = target.const_target;
        target.const_target = false;
        target.more++;
    }
    target.pointer = true;
    return target;
}

static PSCAL_THREAD_LOCAL ClikeSignature *signatures = NULL;

ClikeType clikeFunctionType(ClikeType result, const ClikeType *parameters, int count, bool open) {
    ClikeType type = clikeScalar(TYPE_INT64);
    for (type.function = signatures; type.function; type.function = type.function->next) {
        const ClikeSignature *known = type.function;
        bool same = known->count == count && known->open == open && clikeSameType(&known->result, &result);
        for (int i = 0; same && i < count; i++) same = clikeSameType(&known->parameters[i], &parameters[i]);
        if (same) return type;
    }
    ClikeSignature *made = (ClikeSignature*)calloc(1, sizeof(ClikeSignature));
    if (made && count > 0) made->parameters = (ClikeType*)malloc(sizeof(ClikeType) * (size_t)count);
    if (!made || (count > 0 && !made->parameters)) {
        fprintf(stderr, "Out of memory\n");
        exit(EXIT_FAILURE);
    }
    made->result = result;
    made->open = open;
    made->count = count;
    if (count > 0) memcpy(made->parameters, parameters, sizeof(ClikeType) * (size_t)count);
    made->next = signatures;
    signatures = made;
    type.function = made;
    return type;
}

void clikeFreeSignatures(void) {
    while (signatures) {
        ClikeSignature *next = signatures->next;
        free(signatures->parameters);
        free(signatures);
        signatures = next;
    }
}

bool clikeIsFunctionPointer(const ClikeType *type) {
    return type->function && !type->pointer && !type->whole && type->dims == 0;
}

VarType clikeTypeVar(const ClikeType *type) {
    if (type->whole) return TYPE_POINTER;
    if (type->dims > 0) return TYPE_ARRAY;
    return type->pointer ? TYPE_POINTER : type->base;
}

bool clikeSameType(const ClikeType *a, const ClikeType *b) {
    if (a->base != b->base || a->record != b->record || a->function != b->function || a->pointer != b->pointer ||
        a->more != b->more || a->whole != b->whole || a->dims != b->dims) {
        return false;
    }
    for (int i = 0; i < a->dims; i++) {
        if (a->dim[i] != b->dim[i]) return false;
    }
    return true;
}

void clikeSetType(ASTNodeClike *node, ClikeType type) {
    if (!node) return;
    node->ctype = type;
    node->var_type = clikeTypeVar(&type);
}

static const char *baseTypeName(const ClikeType *type) {
    switch (type->base) {
        case TYPE_INT32: return "int";
        case TYPE_INT64: return "long";
        case TYPE_FLOAT: return "float";
        case TYPE_DOUBLE: return "double";
        case TYPE_LONG_DOUBLE: return "long double";
        case TYPE_CHAR: return "char";
        case TYPE_BYTE: return "byte";
        case TYPE_WORD: return "word";
        case TYPE_BOOLEAN: return "bool";
        case TYPE_INT8: return "int8_t";
        case TYPE_INT16: return "short";
        case TYPE_UINT8: return "uint8";
        case TYPE_UINT16: return "uint16";
        case TYPE_UINT32: return "uint32";
        case TYPE_UINT64: return "uint64";
        case TYPE_VOID: return "void";
        case TYPE_FILE: return "text";
        case TYPE_MEMORYSTREAM: return "mstream";
        case TYPE_STRING:
        case TYPE_UNICODE_STRING: return "str";
        case TYPE_NIL: return "NULL";
        default: return varTypeToString(type->base);
    }
}

// "int (*)(int, char*)". What its parameters are is left out where a function takes or gives another.
static int functionName(const ClikeSignature *function, char *buffer, size_t size) {
    char name[64];
    int used = 0;
#define ADD(...) (used += snprintf(buffer + used, used < (int)size ? size - (size_t)used : 0, __VA_ARGS__))
    const ClikeType *result = &function->result;
    ADD("%s (*)(", result->function ? "function" : clikeTypeName(result, name, sizeof(name)));
    for (int i = 0; i < function->count; i++) {
        const ClikeType *parameter = &function->parameters[i];
        ADD("%s%s", i > 0 ? ", " : "", parameter->function ? "function" : clikeTypeName(parameter, name, sizeof(name)));
    }
    ADD(")");
#undef ADD
    return used < (int)size ? used : (int)size - 1;
}

const char *clikeTypeName(const ClikeType *type, char *buffer, size_t size) {
    int used = type->function ? functionName(type->function, buffer, size)
        : type->base == TYPE_RECORD && type->record
        ? (type->record->unnamed && type->record->alias)
            ? snprintf(buffer, size, "%s", type->record->alias)
            : snprintf(buffer, size, "%s %s", type->record->is_union ? "union" : "struct",
                       type->record->unnamed ? "without a name" : type->record->name)
        : snprintf(buffer, size, "%s", baseTypeName(type));
    for (int i = 0; type->pointer && i <= type->more; i++) {
        used += snprintf(buffer + used, used < (int)size ? size - (size_t)used : 0, "*");
    }
    if (type->whole) used += snprintf(buffer + used, used < (int)size ? size - (size_t)used : 0, " (*)");
    for (int i = 0; i < type->dims && used < (int)size; i++) {
        if (type->dim[i] > 0) used += snprintf(buffer + used, size - (size_t)used, "[%d]", type->dim[i]);
        else used += snprintf(buffer + used, size - (size_t)used, "[]");
    }
    return buffer;
}

ASTNodeClike *newThreadSpawnClike(ASTNodeClike *call) {
    ASTNodeClike *node = newASTNodeClike(TCAST_THREAD_SPAWN, (ClikeToken){0});
    setLeftClike(node, call);
    return node;
}

ASTNodeClike *newThreadJoinClike(ASTNodeClike *expr) {
    ASTNodeClike *node = newASTNodeClike(TCAST_THREAD_JOIN, (ClikeToken){0});
    setLeftClike(node, expr);
    return node;
}

static PSCAL_THREAD_LOCAL ClikeToken gLeftOut;
static PSCAL_THREAD_LOCAL bool gHasLeftOut = false;

void clikeForgetTooDeep(void) {
    gHasLeftOut = false;
    astForgetTooDeep();
}

bool clikeHadNoRoomFor(const ASTNodeClike *node) {
    astNoteTooDeep(node ? node->token.line : 0);
    return true;
}

// The loop goes round once for a tree that is built from its leaves up, as the parser does.
static bool mayTake(ASTNodeClike *parent, const ASTNodeClike *child) {
    if (!child) return true;
    int below = child->depth, limit = pscalTreeDepthLimit();
    for (ASTNodeClike *up = parent; up && up->depth <= below; up = up->parent) {
        if (below >= limit) {
            if (!gHasLeftOut) gLeftOut = child->token;
            gHasLeftOut = true;
            return false;
        }
        up->depth = ++below;
    }
    return true;
}

bool clikeTooDeep(ASTNodeClike *root, ClikeToken *at) {
    int most = pscalTreeDepthLimit() / 2;
    if (gHasLeftOut) {
        *at = gLeftOut;
        return true;
    }
    if (!root || root->depth <= most) return false;
    for (ASTNodeClike *node = root; node && most >= 0; most--) {
        *at = node->token;
        ASTNodeClike *deepest = node->left;
        if (node->right && (!deepest || node->right->depth > deepest->depth)) deepest = node->right;
        if (node->third && (!deepest || node->third->depth > deepest->depth)) deepest = node->third;
        for (int i = 0; i < node->child_count; i++) {
            if (!deepest || node->children[i]->depth > deepest->depth) deepest = node->children[i];
        }
        node = deepest;
    }
    return true;
}

void addChildClike(ASTNodeClike *parent, ASTNodeClike *child) {
    if (!parent || !child || !mayTake(parent, child)) return;
    if (parent->child_count == parent->child_capacity) {
        int capacity = parent->child_capacity ? parent->child_capacity * 2 : 4;
        ASTNodeClike **grown = (ASTNodeClike**)realloc(parent->children, sizeof(ASTNodeClike*) * (size_t)capacity);
        if (!grown) {
            fprintf(stderr, "Out of memory\n");
            exit(EXIT_FAILURE);
        }
        parent->children = grown;
        parent->child_capacity = capacity;
    }
    parent->children[parent->child_count++] = child;
    child->parent = parent;
}

void setLeftClike(ASTNodeClike *parent, ASTNodeClike *child) {
    if (!parent || !mayTake(parent, child)) return;
    parent->left = child;
    if (child) child->parent = parent;
}

void setRightClike(ASTNodeClike *parent, ASTNodeClike *child) {
    if (!parent || !mayTake(parent, child)) return;
    parent->right = child;
    if (child) child->parent = parent;
}

void setThirdClike(ASTNodeClike *parent, ASTNodeClike *child) {
    if (!parent || !mayTake(parent, child)) return;
    parent->third = child;
    if (child) child->parent = parent;
}

ASTNodeClike *cloneASTClike(ASTNodeClike *node) {
    if (!node || clikeNoRoomFor(node)) return NULL;
    ASTNodeClike *copy = newASTNodeClike(node->type, node->token);
    copy->var_type = node->var_type;
    copy->ctype = node->ctype;
    copy->decl = node->decl;
    copy->is_const = node->is_const;
    copy->value_before = node->value_before;
    copy->is_static = node->is_static;
    copy->is_extern = node->is_extern;
    copy->initial = node->initial;
    copy->uses_goto = node->uses_goto;
    copy->hoisted = node->hoisted;
    copy->name_tag = node->name_tag;
    copy->has_value = node->has_value;
    copy->value = node->value;
    if (node->text) {
        copy->text = (char*)malloc((size_t)node->token.length + 1);
        if (copy->text) memcpy(copy->text, node->text, (size_t)node->token.length + 1);
        copy->token.lexeme = copy->text;
    }
    if (node->dim_count > 0 && node->array_dim_exprs) {
        copy->array_dim_exprs = (ASTNodeClike**)calloc((size_t)node->dim_count, sizeof(ASTNodeClike*));
        copy->dim_count = copy->array_dim_exprs ? node->dim_count : 0;
        for (int i = 0; i < copy->dim_count; ++i) {
            copy->array_dim_exprs[i] = cloneASTClike(node->array_dim_exprs[i]);
            if (copy->array_dim_exprs[i]) copy->array_dim_exprs[i]->parent = copy;
        }
    }
    setLeftClike(copy, cloneASTClike(node->left));
    setRightClike(copy, cloneASTClike(node->right));
    setThirdClike(copy, cloneASTClike(node->third));
    for (int i = 0; i < node->child_count; ++i) {
        addChildClike(copy, cloneASTClike(node->children[i]));
    }
    return copy;
}

void freeASTClike(ASTNodeClike *node) {
    if (!node || pscalStackLow()) return; // A tree too deep to compile may stay allocated
    for (int i = 0; i < node->child_count; ++i) freeASTClike(node->children[i]);
    freeASTClike(node->left);
    freeASTClike(node->right);
    freeASTClike(node->third);
    free(node->children);
    if (node->array_dim_exprs) {
        for (int i = 0; i < node->dim_count; ++i) {
            freeASTClike(node->array_dim_exprs[i]);
        }
        free(node->array_dim_exprs);
    }
    free(node->text);
    free(node);
}

bool verifyASTClikeLinks(ASTNodeClike *node, ASTNodeClike *expectedParent) {
    if (!node || clikeNoRoomFor(node)) return true;
    bool links_ok = true;
    if (node->parent != expectedParent) {
        fprintf(stderr,
                "[VERIFY] Node %p has parent %p but expected %p\n",
                (void*)node, (void*)node->parent, (void*)expectedParent);
        links_ok = false;
    }
    if (!verifyASTClikeLinks(node->left, node)) links_ok = false;
    if (!verifyASTClikeLinks(node->right, node)) links_ok = false;
    if (!verifyASTClikeLinks(node->third, node)) links_ok = false;
    for (int i = 0; i < node->child_count; ++i) {
        if (!verifyASTClikeLinks(node->children[i], node)) links_ok = false;
    }
    if (node->array_dim_exprs) {
        for (int i = 0; i < node->dim_count; ++i) {
            if (!verifyASTClikeLinks(node->array_dim_exprs[i], node)) links_ok = false;
        }
    }
    return links_ok;
}

const char *clikeNodeTypeToString(ASTNodeTypeClike type) {
    switch (type) {
        case TCAST_PROGRAM: return "PROGRAM";
        case TCAST_VAR_DECL: return "VAR_DECL";
        case TCAST_FUN_DECL: return "FUN_DECL";
        case TCAST_PARAM: return "PARAM";
        case TCAST_COMPOUND: return "COMPOUND";
        case TCAST_IF: return "IF";
        case TCAST_WHILE: return "WHILE";
        case TCAST_FOR: return "FOR";
        case TCAST_DO_WHILE: return "DO_WHILE";
        case TCAST_SWITCH: return "SWITCH";
        case TCAST_CASE: return "CASE";
        case TCAST_BREAK: return "BREAK";
        case TCAST_CONTINUE: return "CONTINUE";
        case TCAST_RETURN: return "RETURN";
        case TCAST_EXPR_STMT: return "EXPR_STMT";
        case TCAST_ASSIGN: return "ASSIGN";
        case TCAST_BINOP: return "BINOP";
        case TCAST_UNOP: return "UNOP";
        case TCAST_TERNARY: return "TERNARY";
        case TCAST_NUMBER: return "NUMBER";
        case TCAST_STRING: return "STRING";
        case TCAST_IDENTIFIER: return "IDENTIFIER";
        case TCAST_ARRAY_ACCESS: return "ARRAY_ACCESS";
        case TCAST_MEMBER: return "MEMBER";
        case TCAST_ADDR: return "ADDR";
        case TCAST_DEREF: return "DEREF";
        case TCAST_SIZEOF: return "SIZEOF";
        case TCAST_CALL: return "CALL";
        case TCAST_STRUCT_DECL: return "STRUCT_DECL";
        case TCAST_THREAD_SPAWN: return "THREAD_SPAWN";
        case TCAST_THREAD_JOIN: return "THREAD_JOIN";
        case TCAST_CAST: return "CAST";
        case TCAST_IMPORT: return "IMPORT";
        case TCAST_ENUM_CONST: return "ENUM_CONST";
        case TCAST_INIT_LIST: return "INIT_LIST";
        case TCAST_DESIGNATED: return "DESIGNATED";
        case TCAST_COMMA: return "COMMA";
        case TCAST_GOTO: return "GOTO";
        case TCAST_LABEL: return "LABEL";
    }
    return "?";
}
