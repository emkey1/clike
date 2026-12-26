#include "clike/opt.h"
#include "clike/lexer.h"
#include "clike/semantics.h"
#include "core/types.h"
#include "core/utils.h"
#include <stdlib.h>

static bool realConstant(const ASTNodeClike *n, double *out) {
    long long value;
    if (n->type == TCAST_NUMBER && clikeIsReal(&n->ctype)) {
        *out = n->token.float_val;
        return true;
    }
    if (!clikeConstValue(n, &value)) return false;
    *out = n->ctype.base == TYPE_UINT64 ? (double)(unsigned long long)value : (double)value;
    return true;
}

static void becomeReal(ASTNodeClike *n, double value) {
    freeASTClike(n->left);
    freeASTClike(n->right);
    n->left = n->right = NULL;
    n->type = TCAST_NUMBER;
    n->token.type = CLIKE_TOKEN_FLOAT_LITERAL;
    n->token.lexeme = NULL;
    n->token.length = 0;
    n->token.float_val = value;
}

static void foldReal(ASTNodeClike *n) {
    double a, b, result;
    VarType type = n->ctype.base;
    if (!clikeIsReal(&n->ctype) || type == TYPE_LONG_DOUBLE || !realConstant(n->left, &a)) return;
    if (type == TYPE_FLOAT) a = (float)a;
    if (n->type == TCAST_UNOP) {
        if (n->token.type == CLIKE_TOKEN_MINUS) becomeReal(n, -a);
        return;
    }
    if (!realConstant(n->right, &b)) return;
    if (type == TYPE_FLOAT) b = (float)b;
    switch (n->token.type) {
        case CLIKE_TOKEN_PLUS: result = a + b; break;
        case CLIKE_TOKEN_MINUS: result = a - b; break;
        case CLIKE_TOKEN_STAR: result = a * b; break;
        case CLIKE_TOKEN_SLASH:
            if (b == 0) return; // The VM reports it, with the line
            result = a / b;
            break;
        default: return;
    }
    becomeReal(n, type == TYPE_FLOAT ? (float)result : result);
}

ASTNodeClike *optimizeClikeAST(ASTNodeClike *node) {
    if (!node) return NULL;
    setLeftClike(node, optimizeClikeAST(node->left));
    setRightClike(node, optimizeClikeAST(node->right));
    setThirdClike(node, optimizeClikeAST(node->third));
    int kept = 0;
    for (int i = 0; i < node->child_count; i++) {
        ASTNodeClike *child = optimizeClikeAST(node->children[i]);
        if (!child) continue;
        child->parent = node;
        node->children[kept++] = child;
    }
    node->child_count = kept;

    if (node->type == TCAST_BINOP || node->type == TCAST_UNOP) {
        foldReal(node);
    } else if (node->type == TCAST_IF) {
        long long value;
        if (!clikeConstValue(node->left, &value)) return node;
        ASTNodeClike *taken = value ? node->right : node->third;
        if (value) node->right = NULL;
        else node->third = NULL;
        freeASTClike(node);
        if (taken) taken->parent = NULL;
        return taken;
    }
    return node;
}
