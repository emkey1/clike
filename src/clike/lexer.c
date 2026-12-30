#include "clike/lexer.h"
#include "core/utils.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *word;
    ClikeTokenType type;
} kKeywords[] = {
    {"int", CLIKE_TOKEN_INT},           {"long", CLIKE_TOKEN_LONG},         {"void", CLIKE_TOKEN_VOID},
    {"float", CLIKE_TOKEN_FLOAT},       {"double", CLIKE_TOKEN_DOUBLE},     {"str", CLIKE_TOKEN_STR},
    {"string", CLIKE_TOKEN_STR},        {"text", CLIKE_TOKEN_TEXT},         {"mstream", CLIKE_TOKEN_MSTREAM},
    {"task", CLIKE_TOKEN_TASK},         {"channel", CLIKE_TOKEN_CHANNEL},   {"char", CLIKE_TOKEN_CHAR},
    {"byte", CLIKE_TOKEN_BYTE},         {"word", CLIKE_TOKEN_WORD},         {"uint8", CLIKE_TOKEN_UINT8},
    {"uint16", CLIKE_TOKEN_UINT16},     {"uint32", CLIKE_TOKEN_UINT32},     {"uint64", CLIKE_TOKEN_UINT64},
    {"if", CLIKE_TOKEN_IF},             {"else", CLIKE_TOKEN_ELSE},         {"while", CLIKE_TOKEN_WHILE},
    {"for", CLIKE_TOKEN_FOR},           {"do", CLIKE_TOKEN_DO},             {"switch", CLIKE_TOKEN_SWITCH},
    {"case", CLIKE_TOKEN_CASE},         {"default", CLIKE_TOKEN_DEFAULT},   {"struct", CLIKE_TOKEN_STRUCT},
    {"enum", CLIKE_TOKEN_ENUM},         {"const", CLIKE_TOKEN_CONST},       {"break", CLIKE_TOKEN_BREAK},
    {"continue", CLIKE_TOKEN_CONTINUE}, {"return", CLIKE_TOKEN_RETURN},     {"import", CLIKE_TOKEN_IMPORT},
    {"spawn", CLIKE_TOKEN_SPAWN},       {"join", CLIKE_TOKEN_JOIN},         {"sizeof", CLIKE_TOKEN_SIZEOF},
};

// Longest first, so that `<<=` isn't read as `<<` and `=`.
static const struct {
    const char *text;
    ClikeTokenType type;
} kOperators[] = {
    {"<<=", CLIKE_TOKEN_SHL_EQUAL},     {">>=", CLIKE_TOKEN_SHR_EQUAL},     {"++", CLIKE_TOKEN_PLUS_PLUS},
    {"+=", CLIKE_TOKEN_PLUS_EQUAL},     {"--", CLIKE_TOKEN_MINUS_MINUS},    {"-=", CLIKE_TOKEN_MINUS_EQUAL},
    {"->", CLIKE_TOKEN_ARROW},          {"*=", CLIKE_TOKEN_STAR_EQUAL},     {"/=", CLIKE_TOKEN_SLASH_EQUAL},
    {"%=", CLIKE_TOKEN_PERCENT_EQUAL},  {"!=", CLIKE_TOKEN_BANG_EQUAL},     {"==", CLIKE_TOKEN_EQUAL_EQUAL},
    {"<<", CLIKE_TOKEN_SHL},            {"<=", CLIKE_TOKEN_LESS_EQUAL},     {">>", CLIKE_TOKEN_SHR},
    {">=", CLIKE_TOKEN_GREATER_EQUAL},  {"&&", CLIKE_TOKEN_AND_AND},        {"&=", CLIKE_TOKEN_BIT_AND_EQUAL},
    {"||", CLIKE_TOKEN_OR_OR},          {"|=", CLIKE_TOKEN_BIT_OR_EQUAL},   {"^=", CLIKE_TOKEN_BIT_XOR_EQUAL},
    {"+", CLIKE_TOKEN_PLUS},            {"-", CLIKE_TOKEN_MINUS},           {"*", CLIKE_TOKEN_STAR},
    {"/", CLIKE_TOKEN_SLASH},           {"%", CLIKE_TOKEN_PERCENT},         {"~", CLIKE_TOKEN_TILDE},
    {"&", CLIKE_TOKEN_BIT_AND},         {"|", CLIKE_TOKEN_BIT_OR},          {"^", CLIKE_TOKEN_BIT_XOR},
    {"!", CLIKE_TOKEN_BANG},            {"=", CLIKE_TOKEN_EQUAL},           {"<", CLIKE_TOKEN_LESS},
    {">", CLIKE_TOKEN_GREATER},         {"?", CLIKE_TOKEN_QUESTION},        {":", CLIKE_TOKEN_COLON},
    {".", CLIKE_TOKEN_DOT},             {";", CLIKE_TOKEN_SEMICOLON},       {",", CLIKE_TOKEN_COMMA},
    {"(", CLIKE_TOKEN_LPAREN},          {")", CLIKE_TOKEN_RPAREN},          {"{", CLIKE_TOKEN_LBRACE},
    {"}", CLIKE_TOKEN_RBRACE},          {"[", CLIKE_TOKEN_LBRACKET},        {"]", CLIKE_TOKEN_RBRACKET},
};

#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

static bool isAlpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

static int hexDigit(char c) {
    if (isDigit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void clikeInitLexer(ClikeLexer *lexer, const char *source) {
    lexer->src = source;
    lexer->pos = 0;
    lexer->line = 1;
    lexer->column = 1;
}

static char peek(const ClikeLexer *lexer) {
    return lexer->src[lexer->pos];
}

static char advance(ClikeLexer *lexer) {
    char c = lexer->src[lexer->pos++];
    if (c == '\n') { lexer->line = pscalNextLine(lexer->line); lexer->column = 1; }
    else lexer->column++;
    return c;
}

// The token from `at` to where the lexer is now.
static ClikeToken makeToken(const ClikeLexer *lexer, const ClikeLexer *at, ClikeTokenType type) {
    ClikeToken t;
    memset(&t, 0, sizeof(t));
    t.type = type;
    t.lexeme = &at->src[at->pos];
    t.length = lexer->pos - at->pos;
    t.line = at->line;
    t.column = at->column;
    t.number_type = TYPE_UNKNOWN;
    return t;
}

static ClikeToken badToken(const ClikeLexer *lexer, const ClikeLexer *at, const char *error) {
    ClikeToken t = makeToken(lexer, at, CLIKE_TOKEN_UNKNOWN);
    t.error = error;
    return t;
}

static bool wordIs(const char *start, int length, const char *word) {
    return (int)strlen(word) == length && strncmp(start, word, (size_t)length) == 0;
}

static ClikeToken identifierOrKeyword(ClikeLexer *lexer) {
    ClikeLexer at = *lexer;
    while (isAlpha(peek(lexer)) || isDigit(peek(lexer))) advance(lexer);
    ClikeToken t = makeToken(lexer, &at, CLIKE_TOKEN_IDENTIFIER);
    for (int i = 0; i < COUNT_OF(kKeywords); i++) {
        if (wordIs(t.lexeme, t.length, kKeywords[i].word)) {
            t.type = kKeywords[i].type;
            break;
        }
    }
    return t;
}

static ClikeToken numberToken(ClikeLexer *lexer) {
    ClikeLexer at = *lexer;
    const char *start = &lexer->src[lexer->pos];
    bool real = false;
    int base = 10;

    if (start[0] == '0' && (start[1] == 'x' || start[1] == 'X') && hexDigit(start[2]) >= 0) {
        base = 16;
        advance(lexer);
        advance(lexer);
        while (hexDigit(peek(lexer)) >= 0) advance(lexer);
    } else {
        while (isDigit(peek(lexer))) advance(lexer);
        if (peek(lexer) == '.') {
            real = true;
            advance(lexer);
            while (isDigit(peek(lexer))) advance(lexer);
        }
        if (peek(lexer) == 'e' || peek(lexer) == 'E') {
            const char *exponent = &lexer->src[lexer->pos + 1];
            if (*exponent == '+' || *exponent == '-') exponent++;
            if (isDigit(*exponent)) {
                real = true;
                while (&lexer->src[lexer->pos] != exponent) advance(lexer);
                while (isDigit(peek(lexer))) advance(lexer);
            }
        }
        if (!real && start[0] == '0') base = 8;
    }
    const char *digits_end = &lexer->src[lexer->pos];

    int longs = 0, unsigneds = 0, floats = 0, others = 0;
    while (isAlpha(peek(lexer)) || isDigit(peek(lexer))) {
        char c = advance(lexer);
        if (c == 'l' || c == 'L') longs++;
        else if (c == 'u' || c == 'U') unsigneds++;
        else if (c == 'f' || c == 'F') floats++;
        else others++;
    }

    if (real) {
        if (others || unsigneds || longs + floats > 1) return badToken(lexer, &at, "bad suffix on a number");
        ClikeToken t = makeToken(lexer, &at, CLIKE_TOKEN_FLOAT_LITERAL);
        t.float_val = floats ? strtof(start, NULL) : longs ? strtold(start, NULL) : strtod(start, NULL);
        t.number_type = floats ? TYPE_FLOAT : longs ? TYPE_LONG_DOUBLE : TYPE_DOUBLE;
        return t;
    }

    if (base == 8) {
        for (const char *d = start; d < digits_end; d++) {
            if (*d > '7') return badToken(lexer, &at, "a number that starts with 0 is octal, and has only the digits 0 to 7");
        }
    }
    if (others || floats || unsigneds > 1 || longs > 2) return badToken(lexer, &at, "bad suffix on a number");
    errno = 0;
    unsigned long long value = strtoull(start, NULL, base);
    if (errno == ERANGE) return badToken(lexer, &at, "the number is too large for any integer type");
    ClikeToken t = makeToken(lexer, &at, CLIKE_TOKEN_NUMBER);
    t.int_val = (long long)value;
    if (value > (unsigned long long)INT64_MAX) {
        if (base == 10 && !unsigneds) {
            return badToken(lexer, &at, "the number is too large for a long; add 'u' for a uint64");
        }
        t.number_type = TYPE_UINT64;
    } else if (unsigneds) {
        t.number_type = longs || value > UINT32_MAX ? TYPE_UINT64 : TYPE_UINT32;
    } else {
        t.number_type = longs || value > INT32_MAX ? TYPE_INT64 : TYPE_INT32;
    }
    return t;
}

static int utf8Encode(unsigned int code, char out[4]) {
    if (code < 0x80) { out[0] = (char)code; return 1; }
    if (code < 0x800) {
        out[0] = (char)(0xC0 | (code >> 6));
        out[1] = (char)(0x80 | (code & 0x3F));
        return 2;
    }
    if (code < 0x10000) {
        out[0] = (char)(0xE0 | (code >> 12));
        out[1] = (char)(0x80 | ((code >> 6) & 0x3F));
        out[2] = (char)(0x80 | (code & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | ((code >> 18) & 0x07));
    out[1] = (char)(0x80 | ((code >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((code >> 6) & 0x3F));
    out[3] = (char)(0x80 | (code & 0x3F));
    return 4;
}

int clikeReadEscape(const char *text, int length, char out[4], int *used) {
    if (length < 2) {
        *used = length > 0 ? length : 0;
        out[0] = '\\';
        return 1;
    }
    char c = text[1];
    *used = 2;
    switch (c) {
        case 'n': out[0] = '\n'; return 1;
        case 't': out[0] = '\t'; return 1;
        case 'r': out[0] = '\r'; return 1;
        case 'a': out[0] = '\a'; return 1;
        case 'b': out[0] = '\b'; return 1;
        case 'f': out[0] = '\f'; return 1;
        case 'v': out[0] = '\v'; return 1;
        case 'e': out[0] = 27; return 1;
        case '\n': return 0;
        case 'x': {
            unsigned int value = 0;
            int i = 2;
            while (i < length && hexDigit(text[i]) >= 0) value = (value << 4) | (unsigned int)hexDigit(text[i++]);
            if (i == 2) break;
            *used = i;
            out[0] = (char)(value & 0xFF);
            return 1;
        }
        case 'u':
        case 'U': {
            int digits = c == 'u' ? 4 : 8;
            unsigned int value = 0;
            int i = 2;
            while (i < length && i < 2 + digits && hexDigit(text[i]) >= 0) {
                value = (value << 4) | (unsigned int)hexDigit(text[i++]);
            }
            if (i != 2 + digits || value > 0x10FFFF) break;
            *used = i;
            return utf8Encode(value, out);
        }
        default:
            if (c >= '0' && c <= '7') {
                unsigned int value = 0;
                int i = 1;
                while (i < length && i < 4 && text[i] >= '0' && text[i] <= '7') {
                    value = (value << 3) | (unsigned int)(text[i++] - '0');
                }
                *used = i;
                out[0] = (char)(value & 0xFF);
                return 1;
            }
            break;
    }
    out[0] = c;
    return 1;
}

// Moves past a quoted literal, its quotes included; false when it isn't closed. A string may run over
// several lines, unlike C's.
static bool skipQuoted(ClikeLexer *lexer, char quote) {
    advance(lexer);
    while (peek(lexer) != quote) {
        // A backslash takes the next character with it, so \" does not end the
        // string and \\" does.
        if (peek(lexer) == '\\' && lexer->src[lexer->pos + 1] != '\0') advance(lexer);
        else if (peek(lexer) == '\0' || (peek(lexer) == '\n' && quote == '\'')) return false;
        advance(lexer);
    }
    advance(lexer);
    return true;
}

static ClikeToken stringToken(ClikeLexer *lexer) {
    ClikeLexer at = *lexer;
    if (!skipQuoted(lexer, '"')) return badToken(lexer, &at, "the string is not closed");
    // The lexeme is the text between the quotes; the parser turns its escapes into characters.
    ClikeToken t = makeToken(lexer, &at, CLIKE_TOKEN_STRING);
    t.lexeme++;
    t.length -= 2;
    return t;
}

static ClikeToken charToken(ClikeLexer *lexer) {
    ClikeLexer at = *lexer;
    if (!skipQuoted(lexer, '\'')) return badToken(lexer, &at, "the character constant is not closed on its line");
    ClikeToken t = makeToken(lexer, &at, CLIKE_TOKEN_CHAR_LITERAL);
    t.lexeme++;
    t.length -= 2;
    char bytes[4] = {t.lexeme[0], 0, 0, 0};
    int used = 1, count = 1;
    if (t.length > 0 && t.lexeme[0] == '\\') count = clikeReadEscape(t.lexeme, t.length, bytes, &used);
    if (t.length == 0) return badToken(lexer, &at, "the character constant is empty");
    if (count != 1 || used != t.length) {
        return badToken(lexer, &at, "a character constant holds one character of one byte; use a string for more");
    }
    t.int_val = (unsigned char)bytes[0];
    return t;
}

static bool atLineStart(const ClikeLexer *lexer) {
    for (int i = lexer->pos; i > 0; i--) {
        char c = lexer->src[i - 1];
        if (c == '\n' || c == PSCAL_PLACE_MARK) return true;
        if (c != ' ' && c != '\t' && c != '\r') return false;
    }
    return true;
}

static void skipLine(ClikeLexer *lexer) {
    while (peek(lexer) != '\n' && peek(lexer) != '\0') {
        if (peek(lexer) == '\\' && lexer->src[lexer->pos + 1] != '\0') advance(lexer);
        advance(lexer);
    }
}

// A line that starts with '#'. The preprocessor has dealt with #include and the #ifdef family
// (preproc.c), so what reaches the lexer is either `#import "x"`, a line that means nothing here, or
// something CLike doesn't have. True when the line was skipped.
static bool directive(ClikeLexer *lexer, ClikeToken *out) {
    ClikeLexer at = *lexer;
    if (!atLineStart(lexer)) {
        advance(lexer);
        *out = badToken(lexer, &at, "unexpected '#'");
        return false;
    }
    advance(lexer);
    int line, column;
    if (at.pos == (int)pscalReadPlaceMark(lexer->src, &line, &column) && peek(lexer) == '!') { // the file's first line
        skipLine(lexer);
        return true;
    }
    while (peek(lexer) == ' ' || peek(lexer) == '\t') advance(lexer);
    const char *word = &lexer->src[lexer->pos];
    while (isAlpha(peek(lexer)) || isDigit(peek(lexer))) advance(lexer);
    int length = (int)(&lexer->src[lexer->pos] - word);
    if (length == 0 || wordIs(word, length, "pragma") || wordIs(word, length, "line") ||
        wordIs(word, length, "warning")) {
        skipLine(lexer);
        return true;
    }
    if (wordIs(word, length, "import")) {
        *out = makeToken(lexer, &at, CLIKE_TOKEN_IMPORT);
        return false;
    }
    const char *error = "this '#' directive is not supported";
    if (wordIs(word, length, "define")) {
        error = "#define with a value is not supported; use a const variable, or a function for a macro";
    } else if (wordIs(word, length, "undef")) {
        error = "#undef is not supported";
    } else if (wordIs(word, length, "if")) {
        error = "#if is not supported; use #ifdef or #ifndef";
    } else if (wordIs(word, length, "error")) {
        error = "the program stops the compilation here with #error";
    } else if (wordIs(word, length, "include")) {
        error = "#include needs \"file\" or <file>";
    }
    *out = badToken(lexer, &at, error);
    return false;
}

ClikeToken clikeNextToken(ClikeLexer *lexer) {
    while (1) {
        char c = peek(lexer);
        char next = c != '\0' ? lexer->src[lexer->pos + 1] : '\0';
        ClikeLexer at = *lexer;
        if (c == '\0') return makeToken(lexer, &at, CLIKE_TOKEN_EOF);
        if (isspace((unsigned char)c)) { advance(lexer); continue; }
        size_t mark = pscalReadPlaceMark(&lexer->src[lexer->pos], &lexer->line, &lexer->column);
        if (mark) { lexer->pos += (int)mark; continue; }
        if (c == '\\' && (next == '\n' || next == '\r')) { advance(lexer); continue; }
        if (c == '#') {
            ClikeToken t;
            if (directive(lexer, &t)) continue;
            return t;
        }
        if (c == '/' && next == '/') {
            skipLine(lexer);
            continue;
        }
        if (c == '/' && next == '*') {
            advance(lexer);
            advance(lexer);
            while (peek(lexer) != '\0' && !(peek(lexer) == '*' && lexer->src[lexer->pos + 1] == '/')) advance(lexer);
            if (peek(lexer) == '\0') return badToken(lexer, &at, "the comment is not closed");
            advance(lexer);
            advance(lexer);
            continue;
        }
        if (isAlpha(c)) return identifierOrKeyword(lexer);
        if (isDigit(c) || (c == '.' && isDigit(next))) return numberToken(lexer);
        if (c == '"') return stringToken(lexer);
        if (c == '\'') return charToken(lexer);
        for (int i = 0; i < COUNT_OF(kOperators); i++) {
            int length = (int)strlen(kOperators[i].text);
            if (strncmp(&lexer->src[lexer->pos], kOperators[i].text, (size_t)length) != 0) continue;
            for (int k = 0; k < length; k++) advance(lexer);
            return makeToken(lexer, &at, kOperators[i].type);
        }
        advance(lexer);
        while ((peek(lexer) & 0xC0) == 0x80) advance(lexer); // the rest of a UTF-8 character
        return badToken(lexer, &at, "unexpected character");
    }
}

const char* clikeTokenTypeToString(ClikeTokenType type) {
    switch(type) {
        case CLIKE_TOKEN_INT: return "TOKEN_INT";
        case CLIKE_TOKEN_LONG: return "TOKEN_LONG";
        case CLIKE_TOKEN_LONG_LONG: return "TOKEN_LONG_LONG";
        case CLIKE_TOKEN_VOID: return "TOKEN_VOID";
        case CLIKE_TOKEN_FLOAT: return "TOKEN_FLOAT";
        case CLIKE_TOKEN_DOUBLE: return "TOKEN_DOUBLE";
        case CLIKE_TOKEN_LONG_DOUBLE: return "TOKEN_LONG_DOUBLE";
        case CLIKE_TOKEN_STR: return "TOKEN_STR";
        case CLIKE_TOKEN_TEXT: return "TOKEN_TEXT";
        case CLIKE_TOKEN_MSTREAM: return "TOKEN_MSTREAM";
        case CLIKE_TOKEN_TASK: return "TOKEN_TASK";
        case CLIKE_TOKEN_CHANNEL: return "TOKEN_CHANNEL";
        case CLIKE_TOKEN_IF: return "TOKEN_IF";
        case CLIKE_TOKEN_ELSE: return "TOKEN_ELSE";
        case CLIKE_TOKEN_WHILE: return "TOKEN_WHILE";
        case CLIKE_TOKEN_FOR: return "TOKEN_FOR";
        case CLIKE_TOKEN_DO: return "TOKEN_DO";
        case CLIKE_TOKEN_SWITCH: return "TOKEN_SWITCH";
        case CLIKE_TOKEN_CASE: return "TOKEN_CASE";
        case CLIKE_TOKEN_DEFAULT: return "TOKEN_DEFAULT";
        case CLIKE_TOKEN_STRUCT: return "TOKEN_STRUCT";
        case CLIKE_TOKEN_ENUM: return "TOKEN_ENUM";
        case CLIKE_TOKEN_CONST: return "TOKEN_CONST";
        case CLIKE_TOKEN_BREAK: return "TOKEN_BREAK";
        case CLIKE_TOKEN_CONTINUE: return "TOKEN_CONTINUE";
        case CLIKE_TOKEN_RETURN: return "TOKEN_RETURN";
        case CLIKE_TOKEN_IMPORT: return "TOKEN_IMPORT";
        case CLIKE_TOKEN_SPAWN: return "TOKEN_SPAWN";
        case CLIKE_TOKEN_JOIN: return "TOKEN_JOIN";
        case CLIKE_TOKEN_SIZEOF: return "TOKEN_SIZEOF";
        case CLIKE_TOKEN_IDENTIFIER: return "TOKEN_IDENTIFIER";
        case CLIKE_TOKEN_NUMBER: return "TOKEN_NUMBER";
        case CLIKE_TOKEN_FLOAT_LITERAL: return "TOKEN_FLOAT_LITERAL";
        case CLIKE_TOKEN_CHAR_LITERAL: return "TOKEN_CHAR";
        case CLIKE_TOKEN_CHAR: return "TOKEN_CHAR_TYPE";
        case CLIKE_TOKEN_BYTE: return "TOKEN_BYTE";
        case CLIKE_TOKEN_WORD: return "TOKEN_WORD";
        case CLIKE_TOKEN_UINT8: return "TOKEN_UINT8";
        case CLIKE_TOKEN_UINT16: return "TOKEN_UINT16";
        case CLIKE_TOKEN_UINT32: return "TOKEN_UINT32";
        case CLIKE_TOKEN_UINT64: return "TOKEN_UINT64";
        case CLIKE_TOKEN_STRING: return "TOKEN_STRING";
        case CLIKE_TOKEN_PLUS: return "+";
        case CLIKE_TOKEN_PLUS_EQUAL: return "+=";
        case CLIKE_TOKEN_MINUS: return "-";
        case CLIKE_TOKEN_MINUS_EQUAL: return "-=";
        case CLIKE_TOKEN_PLUS_PLUS: return "++";
        case CLIKE_TOKEN_MINUS_MINUS: return "--";
        case CLIKE_TOKEN_STAR: return "*";
        case CLIKE_TOKEN_STAR_EQUAL: return "*=";
        case CLIKE_TOKEN_SLASH: return "/";
        case CLIKE_TOKEN_SLASH_EQUAL: return "/=";
        case CLIKE_TOKEN_PERCENT: return "%";
        case CLIKE_TOKEN_PERCENT_EQUAL: return "%=";
        case CLIKE_TOKEN_TILDE: return "~";
        case CLIKE_TOKEN_BIT_AND: return "&";
        case CLIKE_TOKEN_BIT_AND_EQUAL: return "&=";
        case CLIKE_TOKEN_BIT_OR: return "|";
        case CLIKE_TOKEN_BIT_OR_EQUAL: return "|=";
        case CLIKE_TOKEN_BIT_XOR: return "^";
        case CLIKE_TOKEN_BIT_XOR_EQUAL: return "^=";
        case CLIKE_TOKEN_SHL: return "<<";
        case CLIKE_TOKEN_SHL_EQUAL: return "<<=";
        case CLIKE_TOKEN_SHR: return ">>";
        case CLIKE_TOKEN_SHR_EQUAL: return ">>=";
        case CLIKE_TOKEN_BANG: return "!";
        case CLIKE_TOKEN_BANG_EQUAL: return "!=";
        case CLIKE_TOKEN_EQUAL: return "=";
        case CLIKE_TOKEN_EQUAL_EQUAL: return "==";
        case CLIKE_TOKEN_LESS: return "<";
        case CLIKE_TOKEN_LESS_EQUAL: return "<=";
        case CLIKE_TOKEN_GREATER: return ">";
        case CLIKE_TOKEN_GREATER_EQUAL: return ">=";
        case CLIKE_TOKEN_AND_AND: return "&&";
        case CLIKE_TOKEN_OR_OR: return "||";
        case CLIKE_TOKEN_QUESTION: return "?";
        case CLIKE_TOKEN_COLON: return ":";
        case CLIKE_TOKEN_DOT: return ".";
        case CLIKE_TOKEN_ARROW: return "->";
        case CLIKE_TOKEN_SEMICOLON: return ";";
        case CLIKE_TOKEN_COMMA: return ",";
        case CLIKE_TOKEN_LPAREN: return "(";
        case CLIKE_TOKEN_RPAREN: return ")";
        case CLIKE_TOKEN_LBRACE: return "{";
        case CLIKE_TOKEN_RBRACE: return "}";
        case CLIKE_TOKEN_LBRACKET: return "[";
        case CLIKE_TOKEN_RBRACKET: return "]";
        case CLIKE_TOKEN_EOF: return "EOF";
        default: return "UNKNOWN";
    }
}
