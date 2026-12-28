#include "clike/opt.h"
#include "clike/lexer.h"
#include "clike/semantics.h"
#include "core/types.h"
#include "core/utils.h"
#include <stdlib.h>

// As an operand beside a real of `type`: rounded to it, once.
static bool realConstant(const ASTNodeClike *n, VarType type, double *out) {
    bool single = type == TYPE_FLOAT;
    long long value;
    if (n->type == TCAST_NUMBER && clikeIsReal(&n->ctype)) {
        *out = single ? (float)n->token.float_val : n->token.float_val;
    } else if (!clikeConstValue(n, &value)) {
        return false;
    } else if (n->ctype.base == TYPE_UINT64) {
        unsigned long long whole = (unsigned long long)value;
        *out = single ? (float)whole : (double)whole;
    } else {
        *out = single ? (float)value : (double)value;
    }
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
    if (!clikeIsReal(&n->ctype) || type == TYPE_LONG_DOUBLE || !realConstant(n->left, type, &a)) return;
    if (n->type == TCAST_UNOP) {
        if (n->token.type == CLIKE_TOKEN_MINUS) becomeReal(n, -a);
        return;
    }
    if (!realConstant(n->right, type, &b)) return;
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
    if (clikeNoRoomFor(node)) return node;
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
