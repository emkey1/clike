#include "clike/macros.h"
#include "clike/errors.h"
#include "clike/lexer.h"
#include "clike/library.h"
#include "core/preproc.h"
#include "core/utils.h"
#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MOST_PARAMETERS 64
#define MOST_CALLS_DEEP 200
#define MOST_PIECES 4000000 // What a file's macros may grow to, so that no small file fills the memory

// The macros that must not be replaced in a piece again, because it came out of them.
typedef struct Hidden {
    const char *name;
    struct Hidden *next;
} Hidden;

typedef enum { PIECE_NAME, PIECE_NUMBER, PIECE_QUOTED, PIECE_OTHER, PIECE_NOTHING } PieceKind;

typedef struct Piece {
    struct Piece *next;
    PieceKind kind;
    const char *text;
    int length;
    bool blank;         // There are blanks or a comment before it
    const char *before; // Those, for a piece of the file
    int before_length;
    int order;          // Which piece of the file it is, from 1; 0 for one that a macro made
    int line, column;
    Hidden *hidden;
} Piece;

typedef struct {
    const char *name;
    bool has_parameters;
    bool takes_more; // Its last parameter is __VA_ARGS__
    const char *parameters[MOST_PARAMETERS];
    int parameter_count;
    Piece *body;
} Macro;

typedef struct Block {
    struct Block *next;
    size_t used, size;
    _Alignas(max_align_t) char data[];
} Block;

struct ClikeMacros {
    const char *path;
    const char **names; // names[i] is macros[i]'s
    Macro **macros;
    int count, capacity;
    Block *kept;  // The macros
    Block *work;  // What the text now being expanded needs
    int depth;
    long pieces;
    bool failed;  // The text now being expanded has had its error
};

void clikeTextAdd(ClikeText *to, const char *text, size_t length) {
    if (!text || length == 0) return;
    if (to->length + length + 1 > to->capacity) {
        size_t capacity = to->capacity ? to->capacity : 64;
        while (capacity < to->length + length + 1) capacity *= 2;
        char *grown = (char *)realloc(to->data, capacity);
        if (!grown) return;
        to->data = grown;
        to->capacity = capacity;
    }
    memcpy(to->data + to->length, text, length);
    to->length += length;
    to->data[to->length] = '\0';
}

static void *take(Block **from, size_t size) {
    size = (size + _Alignof(max_align_t) - 1) & ~(_Alignof(max_align_t) - 1);
    if (!*from || (*from)->size - (*from)->used < size) {
        size_t room = size > 16384 ? size : 16384;
        Block *block = (Block *)malloc(sizeof(Block) + room);
        if (!block) {
            fprintf(stderr, "Out of memory\n");
            exit(EXIT_FAILURE);
        }
        block->next = *from;
        block->used = 0;
        block->size = room;
        *from = block;
    }
    void *at = (*from)->data + (*from)->used;
    (*from)->used += size;
    return memset(at, 0, size);
}

static const char *takeText(Block **from, const char *text, size_t length) {
    char *copy = (char *)take(from, length + 1);
    memcpy(copy, text, length);
    return copy;
}

static void giveBack(Block **blocks) {
    while (*blocks) {
        Block *next = (*blocks)->next;
        free(*blocks);
        *blocks = next;
    }
}

static void complain(ClikeMacros *m, int line, const char *format, ...) {
    if (m->failed) return;
    m->failed = true;
    char message[256];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    fprintf(stderr, "Preprocessor error at %s: %s\n", pscalPlaceName(line, 0), message);
    clike_error_count++;
}

ClikeMacros *clikeNewMacros(const char *path) {
    ClikeMacros *m = (ClikeMacros *)calloc(1, sizeof(ClikeMacros));
    if (m) m->path = path ? path : "";
    return m;
}

void clikeFreeMacros(ClikeMacros *m) {
    if (!m) return;
    giveBack(&m->kept);
    giveBack(&m->work);
    free(m->names);
    free(m->macros);
    free(m);
}

// ---- Text into pieces -------------------------------------------------------------------------------

static bool startsName(char c) { return isalpha((unsigned char)c) || c == '_'; }
static bool inName(char c) { return isalnum((unsigned char)c) || c == '_'; }

// Where the blanks and comments that start at `c` end.
static const char *skipBlanks(const char *c, const char *end, bool in_comment) {
    while (c < end) {
        if (in_comment || (c[0] == '/' && c + 1 < end && c[1] == '*')) {
            if (!in_comment) c += 2;
            in_comment = false;
            while (c < end && !(c[0] == '*' && c + 1 < end && c[1] == '/')) c++;
            c = end - c < 2 ? end : c + 2;
        } else if (c[0] == '/' && c + 1 < end && c[1] == '/') {
            while (c < end && *c != '\n') c += c[0] == '\\' && c + 1 < end ? 2 : 1;
        } else if (isspace((unsigned char)*c)) {
            c++;
        } else if (*c == '\\' && c + 1 < end && (c[1] == '\n' || c[1] == '\r')) {
            c += 2;
        } else {
            break;
        }
    }
    return c;
}

static const char *const kLongSigns[] = {"<<=", ">>=", "...", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=",
                                         "&&", "||", "+=", "-=", "*=", "/=", "%=", "&=", "^=", "|=", "##"};

static const char *endOfPiece(const char *c, const char *end, PieceKind *kind) {
    const char *start = c;
    if (startsName(*c)) {
        *kind = PIECE_NAME;
        while (c < end && inName(*c)) c++;
        return c;
    }
    if (isdigit((unsigned char)*c) || (*c == '.' && c + 1 < end && isdigit((unsigned char)c[1]))) {
        *kind = PIECE_NUMBER;
        bool hex = c + 1 < end && c[0] == '0' && (c[1] == 'x' || c[1] == 'X');
        while (c < end && (inName(*c) || *c == '.')) {
            bool exponent = !hex && (*c == 'e' || *c == 'E');
            c++;
            if (exponent && c < end && (*c == '+' || *c == '-')) c++;
        }
        return c;
    }
    if (*c == '"' || *c == '\'') {
        *kind = PIECE_QUOTED;
        for (c++; c < end && *c != *start; c++) {
            if (*c == '\\' && c + 1 < end) c++;
            else if (*c == '\n' && *start == '\'') return start + 1; // A lone quote; the lexer says what is wrong
        }
        return c < end ? c + 1 : end;
    }
    *kind = PIECE_OTHER;
    for (size_t i = 0; i < sizeof(kLongSigns) / sizeof(kLongSigns[0]); i++) {
        size_t length = strlen(kLongSigns[i]);
        if ((size_t)(end - c) >= length && memcmp(c, kLongSigns[i], length) == 0) return c + length;
    }
    return c + 1;
}

// Moves a place in the file over text[from..to).
static void movePlace(int *line, int *column, const char *from, const char *to) {
    for (; from < to; from++) {
        if (*from == '\n') {
            *line = pscalNextLine(*line);
            *column = 1;
        } else {
            (*column)++;
        }
    }
}

// The pieces of a text; what is behind the last one starts at `*rest`, whose place is left in line and column.
static Piece *cut(Block **blocks, const char *text, const char *end, int *line, int *column, bool in_comment, const char **rest) {
    Piece *first = NULL, **last = &first;
    int order = 0;
    const char *c = text;
    for (;;) {
        const char *blanks = c;
        c = skipBlanks(c, end, in_comment);
        in_comment = false;
        if (c >= end) {
            if (rest) *rest = blanks;
            return first;
        }
        movePlace(line, column, blanks, c);
        Piece *piece = (Piece *)take(blocks, sizeof(Piece));
        const char *start = c;
        c = endOfPiece(c, end, &piece->kind);
        piece->text = start;
        piece->length = (int)(c - start);
        piece->before = blanks;
        piece->before_length = (int)(start - blanks);
        piece->blank = start > blanks;
        piece->order = ++order;
        piece->line = *line;
        piece->column = *column;
        movePlace(line, column, start, c);
        *last = piece;
        last = &piece->next;
    }
}

static bool is(const Piece *piece, const char *text) {
    return piece && (int)strlen(text) == piece->length && memcmp(piece->text, text, (size_t)piece->length) == 0;
}

// ---- The table --------------------------------------------------------------------------------------

static int indexOf(const ClikeMacros *m, const char *name, size_t length) {
    for (int i = 0; i < m->count; i++) {
        if (strncmp(m->names[i], name, length) == 0 && m->names[i][length] == '\0') return i;
    }
    return -1;
}

const char **clikeMacroNames(const ClikeMacros *m, int *count) {
    *count = m->count;
    return m->names;
}

bool clikeIsDefined(const ClikeMacros *m, const char *name) {
    static const char *const kAlways[] = {"__LINE__", "__FILE__", "__STDC__", "__CLIKE__"};
    if (indexOf(m, name, strlen(name)) >= 0 || clikeKnownConstant(name, (int)strlen(name))) return true;
    for (size_t i = 0; i < sizeof(kAlways) / sizeof(kAlways[0]); i++) {
        if (strcmp(name, kAlways[i]) == 0) return true;
    }
    return preprocConditionHolds(name, m->names, m->count);
}

void clikeForgetMacro(ClikeMacros *m, const char *name) {
    int i = indexOf(m, name, strlen(name));
    if (i < 0) return;
    m->count--;
    m->names[i] = m->names[m->count];
    m->macros[i] = m->macros[m->count];
}

static int parameterOf(const Macro *macro, const Piece *piece) {
    for (int i = 0; piece && piece->kind == PIECE_NAME && i < macro->parameter_count; i++) {
        if (is(piece, macro->parameters[i])) return i;
    }
    return -1;
}

// Reads `(a, b, ...)` at `piece` into the macro; the piece behind it, or NULL and a message.
static bool readParameters(ClikeMacros *m, Macro *macro, Piece **at, int line) {
    Piece *piece = (*at)->next;
    macro->has_parameters = true;
    if (is(piece, ")")) {
        *at = piece->next;
        return true;
    }
    for (;;) {
        bool more = is(piece, "...");
        if (!piece || (!more && piece->kind != PIECE_NAME)) {
            complain(m, line, "the parameters of the macro '%s' are not a list of names in parentheses", macro->name);
            return false;
        }
        if (macro->parameter_count == MOST_PARAMETERS) {
            complain(m, line, "the macro '%s' has more than %d parameters", macro->name, MOST_PARAMETERS);
            return false;
        }
        if (!more && parameterOf(macro, piece) >= 0) {
            complain(m, line, "the macro '%s' has two parameters '%.*s'", macro->name, piece->length, piece->text);
            return false;
        }
        macro->parameters[macro->parameter_count++] =
            more ? "__VA_ARGS__" : takeText(&m->kept, piece->text, (size_t)piece->length);
        macro->takes_more = more;
        piece = piece->next;
        if (is(piece, ")")) {
            *at = piece->next;
            return true;
        }
        if (more || !is(piece, ",")) {
            complain(m, line, more ? "the '...' of the macro '%s' has to be its last parameter"
                                   : "the parameters of the macro '%s' need a ',' between them and a ')' behind them",
                     macro->name);
            return false;
        }
        piece = piece->next;
    }
}

void clikeDefineMacro(ClikeMacros *m, const char *text, int line) {
    m->failed = false;
    const char *copy = takeText(&m->kept, text, strlen(text));
    int at_line = line, column = 1;
    Piece *piece = cut(&m->kept, copy, copy + strlen(copy), &at_line, &column, false, NULL);
    if (!piece || piece->kind != PIECE_NAME) {
        complain(m, line, "#define needs a name");
        return;
    }
    if (is(piece, "defined")) {
        complain(m, line, "'defined' can't be the name of a macro");
        return;
    }
    Macro *macro = (Macro *)take(&m->kept, sizeof(Macro));
    macro->name = takeText(&m->kept, piece->text, (size_t)piece->length);
    piece = piece->next;
    if (is(piece, "(") && !piece->blank && !readParameters(m, macro, &piece, line)) return;
    macro->body = piece;
    if (is(piece, "##")) {
        complain(m, line, "the value of the macro '%s' starts with '##', which joins what is on its two sides", macro->name);
        return;
    }
    for (; piece; piece = piece->next) {
        if (is(piece, "##") && !piece->next) {
            complain(m, line, "the value of the macro '%s' ends with '##', which joins what is on its two sides", macro->name);
            return;
        }
        if (macro->has_parameters && is(piece, "#") && parameterOf(macro, piece->next) < 0) {
            complain(m, line, "in the macro '%s' a '#' has no parameter behind it", macro->name);
            return;
        }
    }
    int i = indexOf(m, macro->name, strlen(macro->name));
    if (i < 0) {
        if (m->count == m->capacity) {
            int capacity = m->capacity ? m->capacity * 2 : 16;
            const char **names = (const char **)realloc(m->names, sizeof(char *) * (size_t)capacity);
            if (names) m->names = names;
            Macro **macros = (Macro **)realloc(m->macros, sizeof(Macro *) * (size_t)capacity);
            if (macros) m->macros = macros;
            if (!names || !macros) return;
            m->capacity = capacity;
        }
        i = m->count++;
    }
    m->names[i] = macro->name;
    m->macros[i] = macro;
}

// ---- Replacing --------------------------------------------------------------------------------------

static bool isHidden(const Hidden *hidden, const char *name) {
    for (; hidden; hidden = hidden->next) {
        if (strcmp(hidden->name, name) == 0) return true;
    }
    return false;
}

static Hidden *hide(ClikeMacros *m, const char *name, Hidden *others) {
    if (isHidden(others, name)) return others;
    Hidden *hidden = (Hidden *)take(&m->work, sizeof(Hidden));
    hidden->name = name;
    hidden->next = others;
    return hidden;
}

static Hidden *hideAll(ClikeMacros *m, const Hidden *names, Hidden *others) {
    for (; names; names = names->next) others = hide(m, names->name, others);
    return others;
}

static Hidden *hiddenInBoth(ClikeMacros *m, const Hidden *a, const Hidden *b) {
    Hidden *both = NULL;
    for (; a; a = a->next) {
        if (isHidden(b, a->name)) both = hide(m, a->name, both);
    }
    return both;
}

static Piece *copyPiece(ClikeMacros *m, const Piece *piece) {
    if (++m->pieces > MOST_PIECES) complain(m, piece->line, "the macros here grow to more than %d pieces of text", MOST_PIECES);
    Piece *copy = (Piece *)take(&m->work, sizeof(Piece));
    *copy = *piece;
    copy->next = NULL;
    copy->order = 0;
    return copy;
}

static Piece *madePiece(ClikeMacros *m, const Piece *place, PieceKind kind, const char *text, size_t length) {
    Piece *piece = copyPiece(m, place);
    piece->kind = kind;
    piece->text = takeText(&m->work, text, length);
    piece->length = (int)length;
    return piece;
}

typedef struct {
    Piece *pieces;
    Piece *replaced; // The pieces with their macros replaced, once they are asked for
    bool has_replaced;
} Argument;

static Piece *replaceMacros(ClikeMacros *m, Piece *in);

static Piece *copyList(ClikeMacros *m, const Piece *list) {
    Piece *first = NULL, **last = &first;
    for (; list && !m->failed; list = list->next) {
        *last = copyPiece(m, list);
        last = &(*last)->next;
    }
    return first;
}

static Piece *replacedArgument(ClikeMacros *m, Argument *argument) {
    if (!argument->has_replaced) {
        argument->replaced = replaceMacros(m, copyList(m, argument->pieces));
        argument->has_replaced = true;
    }
    return copyList(m, argument->replaced);
}

// `#parameter`: the argument's text as a string.
static Piece *quoteArgument(ClikeMacros *m, const Piece *place, const Piece *list) {
    ClikeText text = {0};
    clikeTextAdd(&text, "\"", 1);
    for (const Piece *piece = list; piece; piece = piece->next) {
        if (piece != list && piece->blank) clikeTextAdd(&text, " ", 1);
        for (int i = 0; i < piece->length; i++) {
            char c = piece->text[i];
            if (piece->kind == PIECE_QUOTED && (c == '"' || c == '\\')) clikeTextAdd(&text, "\\", 1);
            clikeTextAdd(&text, &c, 1);
        }
    }
    clikeTextAdd(&text, "\"", 1);
    Piece *piece = madePiece(m, place, PIECE_QUOTED, text.data, text.length);
    free(text.data);
    return piece;
}

// `left ## right`.
static Piece *join(ClikeMacros *m, const Piece *left, const Piece *right) {
    if (left->kind == PIECE_NOTHING) return copyPiece(m, right);
    if (right->kind == PIECE_NOTHING) return copyPiece(m, left);
    char *both = (char *)take(&m->work, (size_t)(left->length + right->length) + 1);
    memcpy(both, left->text, (size_t)left->length);
    memcpy(both + left->length, right->text, (size_t)right->length);
    Piece *piece = copyPiece(m, left);
    piece->text = both;
    piece->length = left->length + right->length;
    piece->hidden = hiddenInBoth(m, left->hidden, right->hidden);
    if (endOfPiece(both, both + piece->length, &piece->kind) != both + piece->length || both[0] == '\0') {
        complain(m, left->line, "'##' makes '%.*s', which is not one name, number or sign", piece->length, both);
    }
    return piece;
}

// The macro's body with its arguments in place, every piece of it at `call`'s place.
static Piece *fillIn(ClikeMacros *m, const Macro *macro, Argument *arguments, const Piece *call, Hidden *hidden) {
    Piece *first = NULL, **last = &first;
    Piece *before_last = NULL; // The last piece put into the list
    bool joining = false;
    for (const Piece *b = macro->body; b && !m->failed; b = b->next) {
        if (is(b, "##")) {
            joining = true;
            continue;
        }
        bool will_join = is(b->next, "##");
        int parameter = macro->has_parameters && is(b, "#") ? parameterOf(macro, b->next) : -1;
        Piece *list;
        if (parameter >= 0) {
            list = quoteArgument(m, b, arguments[parameter].pieces);
            list->line = call->line;
            list->column = call->column;
            b = b->next;
            will_join = is(b->next, "##");
        } else if ((parameter = parameterOf(macro, b)) >= 0) {
            bool more = macro->takes_more && parameter == macro->parameter_count - 1;
            if (joining && more && before_last && is(before_last, ",")) {
                // `, ## __VA_ARGS__`: no comma when there are no more arguments
                joining = false;
                if (!arguments[parameter].pieces) {
                    before_last->kind = PIECE_NOTHING;
                    before_last->length = 0;
                }
                list = replacedArgument(m, &arguments[parameter]);
            } else {
                list = joining || will_join ? copyList(m, arguments[parameter].pieces) : replacedArgument(m, &arguments[parameter]);
            }
            if (list) {
                list->blank = b->blank;
            } else {
                list = copyPiece(m, b);
                list->kind = PIECE_NOTHING;
                list->length = 0;
            }
        } else {
            list = copyPiece(m, b);
            list->line = call->line;
            list->column = call->column;
        }
        if (joining && before_last) {
            Piece *joined = join(m, before_last, list);
            joined->blank = before_last->blank;
            joined->next = list->next;
            Piece *old = before_last;
            *old = *joined;
            list = old->next;
            last = &old->next;
            old->next = NULL;
            joining = false;
        }
        *last = list;
        while (*last) {
            before_last = *last;
            last = &(*last)->next;
        }
    }
    for (Piece *piece = first; piece; piece = piece->next) piece->hidden = hideAll(m, hidden, piece->hidden);
    if (first) first->blank = call->blank;
    return first;
}

// Reads the call whose '(' is `open`: the piece behind its ')' and the ')' itself, or false and a message.
static bool readArguments(ClikeMacros *m, const Macro *macro, const Piece *call, Piece *open, Argument *arguments, Piece **close) {
    int count = 0, deep = 0;
    int most = macro->parameter_count;
    Piece *start = open->next, *previous = NULL; // The argument's first piece, and its last so far
    Piece *piece = start;
    for (; piece; piece = piece->next) {
        bool ends = deep == 0 && is(piece, ")");
        bool splits = deep == 0 && is(piece, ",") && !(macro->takes_more && count >= most - 1);
        if (!ends && !splits) {
            if (piece->kind == PIECE_OTHER) deep += is(piece, "(") - is(piece, ")");
            previous = piece;
            continue;
        }
        if (previous) previous->next = NULL;
        if (count < most) arguments[count] = (Argument){.pieces = previous ? start : NULL};
        if (count < most || previous || splits) count++;
        if (ends) break;
        start = piece->next;
        previous = NULL;
    }
    if (!piece) {
        complain(m, call->line, "the call of the macro '%s' has no ')'", macro->name);
        return false;
    }
    *close = piece;
    if (macro->takes_more && count == most - 1) arguments[count++] = (Argument){0};
    if (count == most) return true;
    complain(m, call->line, "the macro '%s' takes %d argument%s, and here it has %d", macro->name, most, most == 1 ? "" : "s", count);
    return false;
}

static Piece *builtinMacro(ClikeMacros *m, const Piece *piece) {
    char number[24];
    if (piece->length < 8 || piece->text[0] != '_') return NULL;
    if (is(piece, "__LINE__")) {
        snprintf(number, sizeof(number), "%d", pscalPlainLine(piece->line));
        return madePiece(m, piece, PIECE_NUMBER, number, strlen(number));
    }
    if (is(piece, "__STDC__") || is(piece, "__CLIKE__")) return madePiece(m, piece, PIECE_NUMBER, "1", 1);
    if (is(piece, "__FILE__")) {
        const char *file = pscalFileOfLine(piece->line);
        Piece name = {.kind = PIECE_QUOTED, .text = file ? file : m->path};
        name.length = (int)strlen(name.text);
        return quoteArgument(m, piece, &name);
    }
    return NULL;
}

static Piece *replaceMacros(ClikeMacros *m, Piece *in) {
    Piece *first = NULL, **last = &first;
    if (++m->depth > MOST_CALLS_DEEP && in) complain(m, in->line, "macro calls are too deep inside one another here");
    while (in && !m->failed) {
        Piece *piece = in;
        Piece *behind = piece->next;
        int i = piece->kind == PIECE_NAME ? indexOf(m, piece->text, (size_t)piece->length) : -1;
        const Macro *macro = i >= 0 && !isHidden(piece->hidden, m->names[i]) ? m->macros[i] : NULL;
        Piece *instead = NULL;
        if (macro && macro->has_parameters) {
            if (is(behind, "(")) {
                Argument *arguments = (Argument *)take(&m->work, sizeof(Argument) * (size_t)(macro->parameter_count + 1));
                Piece *close;
                if (!readArguments(m, macro, piece, behind, arguments, &close)) break;
                Hidden *hidden = hide(m, macro->name, hiddenInBoth(m, piece->hidden, close->hidden));
                behind = close->next;
                instead = fillIn(m, macro, arguments, piece, hidden);
            } else {
                macro = NULL; // Only its name, which stays
            }
        } else if (macro) {
            instead = fillIn(m, macro, NULL, piece, hide(m, macro->name, piece->hidden));
        } else if (piece->kind == PIECE_NAME && i < 0 && (instead = builtinMacro(m, piece))) {
            instead->next = behind;
            *last = instead;
            last = &instead->next;
            in = behind;
            continue;
        }
        if (macro) {
            Piece **end = &instead;
            while (*end) end = &(*end)->next;
            *end = behind;
            in = instead;
            continue;
        }
        if (piece->kind != PIECE_NOTHING) {
            *last = piece;
            last = &piece->next;
        }
        in = behind;
    }
    *last = NULL;
    m->depth--;
    return first;
}

static void addMark(ClikeText *out, int line, int column) {
    char mark[PSCAL_PLACE_MARK_SIZE];
    pscalPlaceMark(mark, line, column);
    clikeTextAdd(out, " ", 1); // Where the marks are taken out, two names must not become one
    clikeTextAdd(out, mark, strlen(mark));
}

void clikeExpandMacros(ClikeMacros *m, const char *text, size_t length, int line, bool in_comment, ClikeText *out) {
    m->failed = false;
    m->depth = 0;
    int column = 1;
    const char *rest = text;
    Piece *pieces = cut(&m->work, text, text + length, &line, &column, in_comment, &rest);
    Piece *last_piece = pieces;
    while (last_piece && last_piece->next) last_piece = last_piece->next;
    int last_order = last_piece ? last_piece->order : 0;
    pieces = replaceMacros(m, pieces);
    int expected = 1;
    for (const Piece *piece = pieces; piece; piece = piece->next) {
        if (piece->order == expected) clikeTextAdd(out, piece->before, (size_t)piece->before_length);
        else addMark(out, piece->line, piece->column);
        clikeTextAdd(out, piece->text, (size_t)piece->length);
        expected = piece->order ? piece->order + 1 : -1;
    }
    if (expected != last_order + 1) addMark(out, line, column);
    clikeTextAdd(out, rest, (size_t)(text + length - rest));
    giveBack(&m->work);
}

// ---- #if --------------------------------------------------------------------------------------------

typedef struct {
    ClikeMacros *macros;
    const Piece *at;
    int line;
} Condition;

typedef struct {
    long long value;
    bool is_unsigned;
} Number;

static bool nextIs(Condition *c, const char *sign) {
    if (!is(c->at, sign)) return false;
    c->at = c->at->next;
    return true;
}

static Number choice(Condition *c, bool counts);

static Number lone(Condition *c, bool counts) {
    const Piece *piece = c->at;
    Number number = {0, false};
    if (!piece) {
        complain(c->macros, c->line, "the condition of this #if ends too early");
        return number;
    }
    c->at = piece->next;
    if (is(piece, "(")) {
        number = choice(c, counts);
        if (!nextIs(c, ")")) complain(c->macros, c->line, "a '(' in the condition of this #if has no ')'");
        return number;
    }
    if (is(piece, "-") || is(piece, "+") || is(piece, "~") || is(piece, "!")) {
        if (++c->macros->depth > MOST_CALLS_DEEP) complain(c->macros, c->line, "the condition of this #if is too deep");
        else number = lone(c, counts);
        c->macros->depth--;
        if (is(piece, "-")) number.value = (long long)(0 - (unsigned long long)number.value);
        else if (is(piece, "~")) number.value = ~number.value;
        else if (is(piece, "!")) number = (Number){!number.value, false};
        return number;
    }
    if (piece->kind == PIECE_NAME) {
        const ClikeConstant *constant = clikeKnownConstant(piece->text, piece->length);
        if (constant && !constant->is_real) return (Number){constant->number, constant->type == TYPE_UINT64};
        return number; // C takes every other name for 0
    }
    if (piece->kind == PIECE_NUMBER || (piece->kind == PIECE_QUOTED && piece->text[0] == '\'')) {
        ClikeLexer lexer;
        clikeInitLexer(&lexer, takeText(&c->macros->work, piece->text, (size_t)piece->length));
        ClikeToken token = clikeNextToken(&lexer);
        if (token.type == CLIKE_TOKEN_NUMBER || token.type == CLIKE_TOKEN_CHAR_LITERAL) {
            return (Number){token.int_val, token.number_type == TYPE_UINT64 || token.number_type == TYPE_UINT32};
        }
    }
    complain(c->macros, c->line, "'%.*s' can't be in the condition of an #if, which works with whole numbers",
             piece->length > 40 ? 40 : piece->length, piece->text);
    return number;
}

typedef struct {
    const char *sign;
    int binds;
} BinarySign;

static const BinarySign kBinarySigns[] = {{"||", 1}, {"&&", 2}, {"|", 3},  {"^", 4},  {"&", 5}, {"==", 6}, {"!=", 6},
                                          {"<", 7},  {">", 7},  {"<=", 7}, {">=", 7}, {"<<", 8}, {">>", 8}, {"+", 9},
                                          {"-", 9},  {"*", 10}, {"/", 10}, {"%", 10}};

static Number calculate(Condition *c, const char *sign, Number a, Number b, bool counts) {
    bool u = a.is_unsigned || b.is_unsigned;
    unsigned long long x = (unsigned long long)a.value, y = (unsigned long long)b.value;
    switch (sign[0]) {
        case '|': return sign[1] ? (Number){a.value || b.value, false} : (Number){a.value | b.value, u};
        case '&': return sign[1] ? (Number){a.value && b.value, false} : (Number){a.value & b.value, u};
        case '^': return (Number){a.value ^ b.value, u};
        case '=': return (Number){a.value == b.value, false};
        case '!': return (Number){a.value != b.value, false};
        case '+': return (Number){(long long)(x + y), u};
        case '-': return (Number){(long long)(x - y), u};
        case '*': return (Number){(long long)(x * y), u};
        case '/':
        case '%':
            if (b.value == 0) {
                if (counts) complain(c->macros, c->line, "the condition of this #if divides by zero");
                return (Number){0, u};
            }
            if (u) return (Number){(long long)(sign[0] == '/' ? x / y : x % y), true};
            if (b.value == -1) return (Number){sign[0] == '/' ? (long long)(0 - x) : 0, false};
            return (Number){sign[0] == '/' ? a.value / b.value : a.value % b.value, false};
        case '<':
            if (sign[1] == '<') return (Number){(long long)(x << (y & 63)), a.is_unsigned};
            if (sign[1] == '=') return (Number){u ? x <= y : a.value <= b.value, false};
            return (Number){u ? x < y : a.value < b.value, false};
        default:
            if (sign[1] == '>') return (Number){a.is_unsigned ? (long long)(x >> (y & 63)) : a.value >> (y & 63), a.is_unsigned};
            if (sign[1] == '=') return (Number){u ? x >= y : a.value >= b.value, false};
            return (Number){u ? x > y : a.value > b.value, false};
    }
}

static Number binaryFrom(Condition *c, int binds, bool counts) {
    Number left = lone(c, counts);
    while (c->at && !c->macros->failed) {
        const BinarySign *sign = NULL;
        for (size_t i = 0; i < sizeof(kBinarySigns) / sizeof(kBinarySigns[0]); i++) {
            if (is(c->at, kBinarySigns[i].sign)) sign = &kBinarySigns[i];
        }
        if (!sign || sign->binds < binds) break;
        c->at = c->at->next;
        bool matters = counts && !(sign->binds == 1 && left.value) && !(sign->binds == 2 && !left.value);
        Number right = binaryFrom(c, sign->binds + 1, matters);
        left = calculate(c, sign->sign, left, right, counts);
    }
    return left;
}

static Number choice(Condition *c, bool counts) {
    if (++c->macros->depth > MOST_CALLS_DEEP) complain(c->macros, c->line, "the condition of this #if is too deep");
    Number result = c->macros->failed ? (Number){0, false} : binaryFrom(c, 1, counts);
    if (nextIs(c, "?")) {
        Number yes = choice(c, counts && result.value);
        if (!nextIs(c, ":")) complain(c->macros, c->line, "a '?' in the condition of this #if has no ':'");
        Number no = choice(c, counts && !result.value);
        result = result.value ? yes : no;
    }
    c->macros->depth--;
    return result;
}

bool clikeConditionIsTrue(ClikeMacros *m, const char *text, int line) {
    m->failed = false;
    m->depth = 0;
    int at_line = line, column = 1;
    Piece *pieces = cut(&m->work, text, text + strlen(text), &at_line, &column, false, NULL);
    if (!pieces) complain(m, line, "#if needs a condition");
    for (Piece *piece = pieces; piece; piece = piece->next) {
        piece->line = line;
        if (!is(piece, "defined")) continue;
        Piece *name = piece->next;
        bool in_parentheses = is(name, "(");
        if (in_parentheses) name = name->next;
        Piece *end = in_parentheses && name ? name->next : name;
        if (!name || name->kind != PIECE_NAME || (in_parentheses && !is(end, ")"))) {
            complain(m, line, "'defined' needs a name behind it");
            break;
        }
        bool defined = clikeIsDefined(m, takeText(&m->work, name->text, (size_t)name->length));
        piece->kind = PIECE_NUMBER;
        piece->text = defined ? "1" : "0";
        piece->length = 1;
        piece->next = end->next;
    }
    Condition condition = {m, m->failed ? NULL : replaceMacros(m, pieces), line};
    Number result = m->failed ? (Number){0, false} : choice(&condition, true);
    if (condition.at) {
        complain(m, line, "'%.*s' is too much in the condition of this #if", condition.at->length > 40 ? 40 : condition.at->length,
                 condition.at->text);
    }
    giveBack(&m->work);
    return !m->failed && result.value != 0;
}
