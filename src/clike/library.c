#include "clike/library.h"
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#define WHOLE(name, type, value) {name, type, false, (long long)(value), 0}
#define REAL(name, type, value) {name, type, true, 0, value}

// `char` has no sign in CLike, and `long` has 64 bits.
static const ClikeConstant kConstants[] = {
    WHOLE("CHAR_BIT", TYPE_INT32, 8),
    WHOLE("CHAR_MIN", TYPE_INT32, 0),
    WHOLE("CHAR_MAX", TYPE_INT32, 255),
    WHOLE("SCHAR_MIN", TYPE_INT32, INT8_MIN),
    WHOLE("SCHAR_MAX", TYPE_INT32, INT8_MAX),
    WHOLE("UCHAR_MAX", TYPE_INT32, UINT8_MAX),
    WHOLE("SHRT_MIN", TYPE_INT32, INT16_MIN),
    WHOLE("SHRT_MAX", TYPE_INT32, INT16_MAX),
    WHOLE("USHRT_MAX", TYPE_INT32, UINT16_MAX),
    WHOLE("INT_MIN", TYPE_INT32, INT32_MIN),
    WHOLE("INT_MAX", TYPE_INT32, INT32_MAX),
    WHOLE("UINT_MAX", TYPE_UINT32, UINT32_MAX),
    WHOLE("LONG_MIN", TYPE_INT64, INT64_MIN),
    WHOLE("LONG_MAX", TYPE_INT64, INT64_MAX),
    WHOLE("ULONG_MAX", TYPE_UINT64, UINT64_MAX),
    WHOLE("LLONG_MIN", TYPE_INT64, INT64_MIN),
    WHOLE("LLONG_MAX", TYPE_INT64, INT64_MAX),
    WHOLE("ULLONG_MAX", TYPE_UINT64, UINT64_MAX),
    WHOLE("INT8_MIN", TYPE_INT32, INT8_MIN),
    WHOLE("INT8_MAX", TYPE_INT32, INT8_MAX),
    WHOLE("UINT8_MAX", TYPE_INT32, UINT8_MAX),
    WHOLE("INT16_MIN", TYPE_INT32, INT16_MIN),
    WHOLE("INT16_MAX", TYPE_INT32, INT16_MAX),
    WHOLE("UINT16_MAX", TYPE_INT32, UINT16_MAX),
    WHOLE("INT32_MIN", TYPE_INT32, INT32_MIN),
    WHOLE("INT32_MAX", TYPE_INT32, INT32_MAX),
    WHOLE("UINT32_MAX", TYPE_UINT32, UINT32_MAX),
    WHOLE("INT64_MIN", TYPE_INT64, INT64_MIN),
    WHOLE("INT64_MAX", TYPE_INT64, INT64_MAX),
    WHOLE("UINT64_MAX", TYPE_UINT64, UINT64_MAX),
    WHOLE("INTPTR_MIN", TYPE_INT64, INT64_MIN),
    WHOLE("INTPTR_MAX", TYPE_INT64, INT64_MAX),
    WHOLE("SIZE_MAX", TYPE_UINT64, UINT64_MAX),
    WHOLE("RAND_MAX", TYPE_INT32, INT32_MAX),
    WHOLE("false", TYPE_INT32, 0),
    WHOLE("true", TYPE_INT32, 1),
    // errno.h, with the values of the machine the program is compiled on
    WHOLE("E2BIG", TYPE_INT32, E2BIG),
    WHOLE("EACCES", TYPE_INT32, EACCES),
    WHOLE("EAGAIN", TYPE_INT32, EAGAIN),
    WHOLE("EBADF", TYPE_INT32, EBADF),
    WHOLE("EBUSY", TYPE_INT32, EBUSY),
    WHOLE("ECHILD", TYPE_INT32, ECHILD),
    WHOLE("ECONNREFUSED", TYPE_INT32, ECONNREFUSED),
    WHOLE("ECONNRESET", TYPE_INT32, ECONNRESET),
    WHOLE("EDOM", TYPE_INT32, EDOM),
    WHOLE("EEXIST", TYPE_INT32, EEXIST),
    WHOLE("EFAULT", TYPE_INT32, EFAULT),
    WHOLE("EFBIG", TYPE_INT32, EFBIG),
    WHOLE("EINTR", TYPE_INT32, EINTR),
    WHOLE("EINVAL", TYPE_INT32, EINVAL),
    WHOLE("EIO", TYPE_INT32, EIO),
    WHOLE("EISDIR", TYPE_INT32, EISDIR),
    WHOLE("EMFILE", TYPE_INT32, EMFILE),
    WHOLE("EMLINK", TYPE_INT32, EMLINK),
    WHOLE("ENAMETOOLONG", TYPE_INT32, ENAMETOOLONG),
    WHOLE("ENFILE", TYPE_INT32, ENFILE),
    WHOLE("ENODEV", TYPE_INT32, ENODEV),
    WHOLE("ENOENT", TYPE_INT32, ENOENT),
    WHOLE("ENOEXEC", TYPE_INT32, ENOEXEC),
    WHOLE("ENOMEM", TYPE_INT32, ENOMEM),
    WHOLE("ENOSPC", TYPE_INT32, ENOSPC),
    WHOLE("ENOSYS", TYPE_INT32, ENOSYS),
    WHOLE("ENOTDIR", TYPE_INT32, ENOTDIR),
    WHOLE("ENOTEMPTY", TYPE_INT32, ENOTEMPTY),
    WHOLE("ENOTTY", TYPE_INT32, ENOTTY),
    WHOLE("ENXIO", TYPE_INT32, ENXIO),
    WHOLE("EPERM", TYPE_INT32, EPERM),
    WHOLE("EPIPE", TYPE_INT32, EPIPE),
    WHOLE("ERANGE", TYPE_INT32, ERANGE),
    WHOLE("EROFS", TYPE_INT32, EROFS),
    WHOLE("ESPIPE", TYPE_INT32, ESPIPE),
    WHOLE("ESRCH", TYPE_INT32, ESRCH),
    WHOLE("ETIMEDOUT", TYPE_INT32, ETIMEDOUT),
    WHOLE("EWOULDBLOCK", TYPE_INT32, EWOULDBLOCK),
    WHOLE("EXDEV", TYPE_INT32, EXDEV),
    WHOLE("EXIT_SUCCESS", TYPE_INT32, 0),
    WHOLE("EXIT_FAILURE", TYPE_INT32, 1),
    WHOLE("EOF", TYPE_INT32, -1),
    WHOLE("BUFSIZ", TYPE_INT32, 8192),
    WHOLE("SEEK_SET", TYPE_INT32, 0),
    WHOLE("SEEK_CUR", TYPE_INT32, 1),
    WHOLE("SEEK_END", TYPE_INT32, 2),
    WHOLE("CLOCKS_PER_SEC", TYPE_INT64, 1000000),
    WHOLE("FLT_DIG", TYPE_INT32, FLT_DIG),
    WHOLE("DBL_DIG", TYPE_INT32, DBL_DIG),
    WHOLE("FLT_MANT_DIG", TYPE_INT32, FLT_MANT_DIG),
    WHOLE("DBL_MANT_DIG", TYPE_INT32, DBL_MANT_DIG),
    REAL("FLT_MIN", TYPE_FLOAT, FLT_MIN),
    REAL("FLT_MAX", TYPE_FLOAT, FLT_MAX),
    REAL("FLT_EPSILON", TYPE_FLOAT, FLT_EPSILON),
    REAL("DBL_MIN", TYPE_DOUBLE, DBL_MIN),
    REAL("DBL_MAX", TYPE_DOUBLE, DBL_MAX),
    REAL("DBL_EPSILON", TYPE_DOUBLE, DBL_EPSILON),
    REAL("HUGE_VAL", TYPE_DOUBLE, HUGE_VAL),
    REAL("INFINITY", TYPE_FLOAT, INFINITY),
    REAL("NAN", TYPE_FLOAT, NAN),
    REAL("M_E", TYPE_DOUBLE, 2.71828182845904523536),
    REAL("M_LOG2E", TYPE_DOUBLE, 1.44269504088896340736),
    REAL("M_LOG10E", TYPE_DOUBLE, 0.434294481903251827651),
    REAL("M_LN2", TYPE_DOUBLE, 0.693147180559945309417),
    REAL("M_LN10", TYPE_DOUBLE, 2.30258509299404568402),
    REAL("M_PI", TYPE_DOUBLE, 3.14159265358979323846),
    REAL("M_PI_2", TYPE_DOUBLE, 1.57079632679489661923),
    REAL("M_PI_4", TYPE_DOUBLE, 0.785398163397448309616),
    REAL("M_1_PI", TYPE_DOUBLE, 0.318309886183790671538),
    REAL("M_2_PI", TYPE_DOUBLE, 0.636619772367581343076),
    REAL("M_2_SQRTPI", TYPE_DOUBLE, 1.12837916709551257390),
    REAL("M_SQRT2", TYPE_DOUBLE, 1.41421356237309504880),
    REAL("M_SQRT1_2", TYPE_DOUBLE, 0.707106781186547524401),
};

const ClikeConstant *clikeKnownConstant(const char *name, int length) {
    for (size_t i = 0; i < sizeof(kConstants) / sizeof(kConstants[0]); i++) {
        const char *known = kConstants[i].name;
        if ((int)strlen(known) == length && memcmp(known, name, (size_t)length) == 0) return &kConstants[i];
    }
    return NULL;
}

/* The functions of C's library that are written here, in CLike. What needs the VM is in its __cl_ functions
 * (pscal-core's clike_library.inc). A program gets the ones it uses, and may have its own of the same name. */
static const struct { const char *name; const char *source; } kFunctions[] = {
    // string.h
    {"strcpy", "char *strcpy(char *to, const char *from) { __cl_text('c', to, from, 0); return to; }"},
    {"strncpy", "char *strncpy(char *to, const char *from, size_t n) { __cl_text('n', to, from, n); return to; }"},
    {"strcat", "char *strcat(char *to, const char *from) { __cl_text('a', to, from, 0); return to; }"},
    {"strncat", "char *strncat(char *to, const char *from, size_t n) { __cl_text('A', to, from, n); return to; }"},
    {"strncmp", "int strncmp(const char *a, const char *b, size_t n) { return (int)__cl_text('K', a, b, n); }"},
    {"strncasecmp", "int strncasecmp(const char *a, const char *b, size_t n) { return (int)__cl_text('I', a, b, n); }"},
    {"strcoll", "int strcoll(const char *a, const char *b) { return strcmp(a, b); }"},
    {"strnlen", "size_t strnlen(const char *s, size_t most) { size_t n = 0; while (n < most && s[n]) n++; return n; }"},
    {"strchr", "char *strchr(const char *s, int c) { long at = __cl_text('h', s, NULL, c); return at < 0 ? NULL : (char *)(s + at); }"},
    {"strrchr", "char *strrchr(const char *s, int c) { long at = __cl_text('H', s, NULL, c); return at < 0 ? NULL : (char *)(s + at); }"},
    {"strstr", "char *strstr(const char *s, const char *part) { long at = __cl_text('s', s, part, 0); return at < 0 ? NULL : (char *)(s + at); }"},
    {"strspn", "size_t strspn(const char *s, const char *set) { return __cl_text('p', s, set, 0); }"},
    {"strcspn", "size_t strcspn(const char *s, const char *set) { return __cl_text('P', s, set, 0); }"},
    {"strpbrk", "char *strpbrk(const char *s, const char *set) { s += __cl_text('P', s, set, 0); return *s ? (char *)s : NULL; }"},
    {"strdup", "char *strdup(const char *s) { char *copy = malloc(strlen(s) + 1); __cl_text('c', copy, s, 0); return copy; }"},
    {"strndup", "char *strndup(const char *s, size_t most) { size_t n = strnlen(s, most); char *copy = malloc(n + 1); "
                "__cl_text('n', copy, s, n); copy[n] = '\\0'; return copy; }"},
    {"strtok", "char *strtok(char *s, const char *set) { static char *rest; return strtok_r(s, set, &rest); }"},
    {"strtok_r", "char *strtok_r(char *s, const char *set, char **rest) { if (!s) s = *rest; if (!s) return NULL; s += strspn(s, set); "
                 "if (!*s) { *rest = NULL; return NULL; } char *end = s + strcspn(s, set); "
                 "if (*end) { *end = '\\0'; *rest = end + 1; } else { *rest = NULL; } return s; }"},
    {"memchr", "void *memchr(const void *s, int c, size_t n) { const char *p = (const char *)s; "
               "for (size_t i = 0; i < n; i++) if (p[i] == (char)c) return (void *)(p + i); return NULL; }"},
    // ctype.h
    {"isdigit", "int isdigit(int c) { return c >= '0' && c <= '9'; }"},
    {"isxdigit", "int isxdigit(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }"},
    {"isalpha", "int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }"},
    {"isalnum", "int isalnum(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }"},
    {"isupper", "int isupper(int c) { return c >= 'A' && c <= 'Z'; }"},
    {"islower", "int islower(int c) { return c >= 'a' && c <= 'z'; }"},
    {"isspace", "int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }"},
    {"isblank", "int isblank(int c) { return c == ' ' || c == 9; }"},
    {"isprint", "int isprint(int c) { return c >= 32 && c < 127; }"},
    {"isgraph", "int isgraph(int c) { return c > 32 && c < 127; }"},
    {"iscntrl", "int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }"},
    {"ispunct", "int ispunct(int c) { return c > 32 && c < 127 && !isalnum(c); }"},
    {"tolower", "int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }"},
    // stdlib.h
    {"atol", "long atol(const char *s) { return __cl_number(s, 10, 'v'); }"},
    {"atoll", "long atoll(const char *s) { return __cl_number(s, 10, 'v'); }"},
    {"atof", "double atof(const char *s) { return __cl_real(s); }"},
    {"strtol", "long strtol(const char *s, char **end, int base) { if (end) *end = (char *)s + __cl_number(s, base, 'e'); "
               "return __cl_number(s, base, 'v'); }"},
    {"strtoll", "long strtoll(const char *s, char **end, int base) { return strtol(s, end, base); }"},
    {"strtoul", "unsigned long strtoul(const char *s, char **end, int base) { if (end) *end = (char *)s + __cl_number(s, base, 'e'); "
                "return (unsigned long)__cl_number(s, base, 'u'); }"},
    {"strtoull", "unsigned long strtoull(const char *s, char **end, int base) { return strtoul(s, end, base); }"},
    {"strtod", "double strtod(const char *s, char **end) { if (end) *end = (char *)s + __cl_number(s, 10, 'r'); return __cl_real(s); }"},
    {"strtof", "float strtof(const char *s, char **end) { return (float)strtod(s, end); }"},
    {"labs", "long labs(long n) { return n < 0 ? -n : n; }"},
    {"llabs", "long llabs(long n) { return n < 0 ? -n : n; }"},
    {"rand", "int rand() { return (int)__cl_random(0, 0); }"},
    {"srand", "void srand(unsigned seed) { __cl_random(1, seed); }"},
    {"__cl_random", "long __cl_random(int set, unsigned long seed) { static unsigned long state = 1; if (set) { state = seed; return 0; } "
                    "state = state * 6364136223846793005UL + 1442695040888963407UL; return (long)(state >> 33); }"},
    {"abort", "void abort() { fflush(stdout); fprintf(stderr, \"Aborted\\n\"); exit(134); }"},
    {"qsort",
     "void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *)) { "
     "  if (count < 2) return; "
     "  void *from[count]; void *to[count]; "
     "  for (size_t i = 0; i < count; i++) from[i] = __cl_element(base, i, size); "
     "  int in_from = 1; "
     "  for (size_t width = 1; width < count; width *= 2) { "
     "    for (size_t low = 0; low < count; low += 2 * width) { "
     "      size_t middle = low + width < count ? low + width : count, high = low + 2 * width < count ? low + 2 * width : count; "
     "      size_t a = low, b = middle; "
     "      for (size_t k = low; k < high; k++) { "
     "        if (in_from) to[k] = b >= high || (a < middle && compare(from[a], from[b]) <= 0) ? from[a++] : from[b++]; "
     "        else from[k] = b >= high || (a < middle && compare(to[a], to[b]) <= 0) ? to[a++] : to[b++]; "
     "      } "
     "    } "
     "    in_from = !in_from; "
     "  } "
     "  if (in_from) __cl_permute(base, &from[0], count, size); "
     "  else __cl_permute(base, &to[0], count, size); "
     "}"},
    {"bsearch",
     "void *bsearch(const void *key, const void *base, size_t count, size_t size, int (*compare)(const void *, const void *)) { "
     "  size_t low = 0, high = count; "
     "  while (low < high) { "
     "    size_t middle = low + (high - low) / 2; "
     "    void *at = __cl_element(base, middle, size); "
     "    int order = compare(key, at); "
     "    if (order == 0) return at; "
     "    if (order < 0) high = middle; else low = middle + 1; "
     "  } "
     "  return NULL; "
     "}"},
    // stdio.h
    {"puts", "int puts(const char *s) { printf(\"%s\\n\", s); return 1; }"},
    {"putchar", "int putchar(int c) { printf(\"%c\", c); return c & 255; }"},
    {"putc", "int putc(int c, FILE *f) { fprintf(f, \"%c\", c); return c & 255; }"},
    {"fputc", "int fputc(int c, FILE *f) { fprintf(f, \"%c\", c); return c & 255; }"},
    {"fputs", "int fputs(const char *s, FILE *f) { fprintf(f, \"%s\", s); return 1; }"},
    {"getchar", "int getchar() { return __cl_file('g', stdin); }"},
    {"getc", "int getc(FILE *f) { return __cl_file('g', f); }"},
    {"fgetc", "int fgetc(FILE *f) { return __cl_file('g', f); }"},
    {"ungetc", "int ungetc(int c, FILE *f) { return __cl_file('u', f, c, 0); }"},
    {"fgets", "char *fgets(char *s, int size, FILE *f) { return __cl_fgets(s, size, f) < 0 ? NULL : s; }"},
    {"feof", "int feof(FILE *f) { return __cl_file('e', f); }"},
    {"ferror", "int ferror(FILE *f) { return __cl_file('r', f); }"},
    {"clearerr", "void clearerr(FILE *f) { __cl_file('l', f); }"},
    {"fseek", "int fseek(FILE *f, long offset, int whence) { return __cl_file('s', f, offset, whence); }"},
    {"ftell", "long ftell(FILE *f) { return __cl_file('t', f); }"},
    {"rewind", "void rewind(FILE *f) { __cl_file('s', f, 0, 0); __cl_file('l', f); }"},
    {"perror", "void perror(const char *s) { if (s && *s) fprintf(stderr, \"%s: \", s); fprintf(stderr, \"%s\\n\", strerror(__cl_errno())); }"},
    // time.h
    {"time", "time_t time(time_t *t) { time_t now = __cl_clock('t'); if (t) *t = now; return now; }"},
    {"clock", "clock_t clock() { return __cl_clock('c'); }"},
    {"difftime", "double difftime(time_t a, time_t b) { return (double)(a - b); }"},
    // math.h
    {"fabs", "double fabs(double x) { return __cl_math('a', x, 0); }"},
    {"pow", "double pow(double x, double y) { return power(x, y); }"},
    {"fmod", "double fmod(double x, double y) { return __cl_math('m', x, y); }"},
    {"hypot", "double hypot(double x, double y) { return __cl_math('h', x, y); }"},
    {"log", "double log(double x) { return __cl_math('l', x, 0); }"},
    {"log2", "double log2(double x) { return __cl_math('2', x, 0); }"},
    {"exp2", "double exp2(double x) { return __cl_math('e', x, 0); }"},
    {"cbrt", "double cbrt(double x) { return __cl_math('c', x, 0); }"},
    {"asin", "double asin(double x) { return arcsin(x); }"},
    {"acos", "double acos(double x) { return arccos(x); }"},
    {"atan", "double atan(double x) { return arctan(x); }"},
    {"copysign", "double copysign(double x, double y) { return __cl_math('s', x, y); }"},
    {"fmin", "double fmin(double x, double y) { return __cl_math('n', x, y); }"},
    {"fmax", "double fmax(double x, double y) { return __cl_math('x', x, y); }"},
    {"lround", "long lround(double x) { return round(x); }"},
    {"isnan", "int isnan(double x) { return x != x; }"},
    {"isinf", "int isinf(double x) { return x == x && x - x != 0; }"},
    {"isfinite", "int isfinite(double x) { return x - x == 0; }"},
    {"sqrtf", "float sqrtf(float x) { return (float)sqrt(x); }"},
    {"fabsf", "float fabsf(float x) { return (float)fabs(x); }"},
    {"powf", "float powf(float x, float y) { return (float)pow(x, y); }"},
    {"sinf", "float sinf(float x) { return (float)sin(x); }"},
    {"cosf", "float cosf(float x) { return (float)cos(x); }"},
    // The program's start, for a main with parameters
    {CLIKE_START_FUNCTION,
     "int " CLIKE_START_FUNCTION "() { int count = paramcount() + 1; char *values[count + 1]; "
     "for (int i = 0; i < count; i++) values[i] = paramstr(i); values[count] = NULL; return main(count, values); }"},
};

const char *clikeLibraryFunction(const char *name, int length) {
    for (size_t i = 0; i < sizeof(kFunctions) / sizeof(kFunctions[0]); i++) {
        const char *known = kFunctions[i].name;
        if ((int)strlen(known) == length && memcmp(known, name, (size_t)length) == 0) return kFunctions[i].source;
    }
    return NULL;
}
