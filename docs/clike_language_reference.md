# C-Like Language Specification

### **Introduction and Design Philosophy**

This document specifies the C-like language, a front end for the PSCAL virtual machine (VM). The language is designed to offer a familiar, C-style syntax for developers, while compiling down to the same bytecode as the Pascal front end. This allows for a choice of syntactic flavors while targeting a single, unified runtime environment.

The language is strongly typed and supports a range of features common to C and other structured programming languages, including pointers, structs, and a rich set of control flow statements.

### **Lexical Structure**

#### **Comments**

* **Single-line comments:** Start with `//` and extend to the end of the line.
* **Multi-line comments:** Start with `/*` and end with `*/`. These cannot be nested.

#### **Keywords**

The following are C's and cannot be used as identifiers:

* `int`, `long`, `short`, `signed`, `unsigned`, `char`, `float`, `double`, `void`
* `if`, `else`, `while`, `for`, `do`, `switch`, `case`, `default`, `goto`
* `struct`, `union`, `enum`, `typedef`, `const`, `static`, `extern`, `volatile`, `register`, `inline`, `sizeof`
* `break`, `continue`, `return`

CLike's own words can also name a variable, a function or a type of the program, which then hides the word: `str`, `string`, `text`, `mstream`, `byte`, `word`, `uint8`, `uint16`, `uint32`, `uint64`, `task`, `channel`, `import`, `spawn`, `join`.

#### **Identifiers**

Identifiers are used for the names of variables, functions, and user-defined types. They must begin with a letter or an underscore (`_`) and can be followed by any number of letters, digits, or underscores.

#### **Literals**

* **Integer Literals:** Decimal (`123`), hexadecimal (`0x7B`) or, with a leading `0`, octal (`0173`). A literal is an `int` when it fits and a `long` otherwise. The suffix `l` or `ll` makes it a `long`, and `u` a `uint32`, or a `uint64` when it needs one.
* **Floating-Point Literals:** Written with a decimal point or an exponent (`3.14`, `.5`, `2e-3`). They are `double`; the suffix `f` makes a `float` and `l` a `long double`.
* **Character Literals:** One character of one byte in single quotes (e.g., `'a'`), with C's escape sequences: `\n`, `\r`, `\t`, `\a`, `\b`, `\f`, `\v`, `\e`, `\\`, `\'`, `\"`, `\0` and other octal codes, and `\x41`.
* **String Literals:** Enclosed in double quotes (e.g., `"hello"`). They support the same escape sequences, and `\u20ac` and `\U0001f600` for a character by its Unicode number. Literals that follow each other are joined. Unlike in C, a string may run over several lines, and the line ends belong to it.

### **Data Types**

The language supports a variety of built-in data types:

| Keyword | VM Type | Description |
| :--- | :--- | :--- |
| `int` | `TYPE_INT32` | 32-bit signed integer. |
| `short` | `TYPE_INT16` | 16-bit signed integer. |
| `signed char` | `TYPE_INT8` | 8-bit signed integer. |
| `long`, `long long` | `TYPE_INT64` | 64-bit signed integer. |
| `unsigned int`, `unsigned short`, `unsigned long`, `unsigned char` | as `uint32`, `uint16`, `uint64`, `uint8` | The same types by C's names. So are `size_t`, `int32_t`, `uint8_t` and the others of `<stdint.h>`. |
| `bool` | `TYPE_BOOLEAN` | `true` or `false`, which are the numbers 1 and 0. |
| `float` | `TYPE_FLOAT` | 32-bit floating-point number. |
| `double` | `TYPE_DOUBLE` | 64-bit floating-point number. |
| `long double` | `TYPE_LONG_DOUBLE` | The machine's longest real: the same as a `double` on a Mac, an iPhone or an iPad, longer on Linux. There `0.1l` has all its digits and `0.1` those of a `double`, as in C. |
| `char` | `TYPE_CHAR` | One byte, 0 to 255: `char` is unsigned. Put a character outside that range in an `int` or a `str`. |
| `byte`, `uint8` | `TYPE_BYTE`, `TYPE_UINT8` | 8-bit unsigned integer. |
| `word`, `uint16` | `TYPE_WORD`, `TYPE_UINT16` | 16-bit unsigned integer. |
| `uint32` | `TYPE_UINT32` | 32-bit unsigned integer. |
| `uint64` | `TYPE_UINT64` | 64-bit unsigned integer. |
| `str`, `string` | `TYPE_UNICODE_STRING` | Dynamic-length string. |
| `text` | `TYPE_FILE` | File handle for text I/O. |
| `mstream` | `TYPE_MEMORYSTREAM` | In-memory byte stream. |
| `void` | `TYPE_VOID` | Absence of value (used for procedures). |

### **Variables and Constants**

#### **Variable Declarations**

Variables must be declared with their type before they are used. The syntax is:

```c
type identifier;
type identifier = initial_value;
```

**Example:**

```c
int x;
float y = 3.14;
str name = "world";
```

A variable without an initial value starts as 0, an empty string or `NULL`, and so does each element of an array and each field of a struct.

#### **Constant Declarations**

`const` declares a variable that keeps its first value. A `const` integer whose value is known at compile time can be an array's size or a `case` label.

```c
const int MAX_SIZE = 100;
int table[MAX_SIZE];
```

#### **Arrays**

An array's size is known at compile time, and its elements count from 0. An index outside the array is a run-time error. An array can start with a list of values, which also gives the size when there is none between the brackets; what the list leaves out is 0. An array of `char` can start with a string.

```c
int grid[2][3] = {{1, 2, 3}, {4}};
int primes[] = {2, 3, 5, 7};
int sparse[10] = {[2] = 5, [9] = 1};
const char *names[] = {"red", "green"};
char name[16] = "world";
char tag[] = "abc"; // 4 characters, with the 0 at the end
```

#### **Storage**

`static` outside a function keeps a variable or function to its file, and in a function it makes a variable that keeps its value between calls. `extern`, `volatile`, `register` and `inline` are read and change nothing.

### **Expressions and Operators**

The language has C's operators, with C's precedence and results.

| Precedence | Operator | Associativity |
| :--- | :--- | :--- |
| 1 | `()` `[]` `.` `->` `++` `--` | Left-to-right |
| 2 | `!` `~` `-` `+` `*` `&` | Right-to-left |
| 3 | `*` `/` `%` | Left-to-right |
| 4 | `+` `-` | Left-to-right |
| 5 | `<<` `>>` | Left-to-right |
| 6 | `<` `<=` `>` `>=` | Left-to-right |
| 7 | `==` `!=` | Left-to-right |
| 8 | `&` | Left-to-right |
| 9 | `^` | Left-to-right |
| 10 | `|` | Left-to-right |
| 11 | `&&` | Left-to-right |
| 12 | `||` | Left-to-right |
| 13 | `?:` | Right-to-left |
| 14 | `=` `+=` `-=` `*=` `/=` `%=` `&=` `^=` `|=` `<<=` `>>=` | Right-to-left |
| 15 | `,` | Left-to-right |

* An assignment is an expression with the value it stored. `i++` gives the value before the step and `++i` the one after it.
* Integers narrower than `int` are computed as `int`. With a `uint32`, `uint64` or `long` in the operation, the result has C's type for the pair. `/` between integers drops the fraction, and dividing by 0 is a run-time error, also for reals.
* A value is cut to its variable's type when it is stored: `int a = 2147483647; a = a + 1;` gives -2147483648. The result of an `int` operation that is not stored keeps more than 32 bits (C leaves this overflow undefined).
* A real is not stored in an integer variable without a cast: write `int n = (int)x;`, which drops the fraction.
* `+` also joins strings, and a string with a number, which becomes text. `==` and `<` compare the text of two `str` values, but the addresses of two `char*`: use `strcmp` there.
* `sizeof` gives a type's or an expression's size in bytes, as in C, and its value is a `size_t`: unsigned, with 64 bits.

### **Statements**

* **Expression Statements:** Any valid expression followed by a semicolon is a statement.
* **Compound Statements (Blocks):** A sequence of statements enclosed in curly braces (`{}`).
* **`if` Statements:**
    ```c
    if (condition) {
      // ...
    } else {
      // ...
    }
    ```
* **`while` Loops:**
    ```c
    while (condition) {
      // ...
    }
    ```
* **`for` Loops:**
    ```c
    for (initialization; condition; increment) {
      // ...
    }
    ```
* **`do-while` Loops:**
    ```c
    do {
      // ...
    } while (condition);
    ```
* **`switch` Statements:**
    ```c
    switch (expression) {
      case constant_expression:
        // ...
        break;
      default:
        // ...
    }
    ```
  As in C, a case without a `break` runs on into the next one, several labels can share statements, and `default` can stand anywhere. (Before version 2026-12-26-1 each case ended by itself.) `break` leaves the `switch`; `continue` goes on with the loop around it. A `switch` can also be on a `str`, with strings as its labels.
* **`break` and `continue`:** Used to alter the flow of loops and `switch` statements.
* **`return`:** Returns a value from a function.
* **`goto`:** goes on at a label of the same function (`again:`).

### **Functions**

Functions are declared with a return type, a name, and a list of parameters.

```c
return_type function_name(parameter_list) {
  // function body
}
```

**Example:**

```c
int add(int a, int b) {
  return a + b;
}
```

Arguments are passed by value, structs and strings included; an array is passed by its address. Functions can be called before the place where they are declared.

A pointer to a function has C's type, and calling it calls the function. (An `int` can hold one too: `int f = &twice; f(4)`.)

```c
typedef int (*Op)(int, int);
int add(int a, int b) { return a + b; }
int apply(Op op, int a, int b) { return op(a, b); }

int main(void) {
  Op table[] = {add};
  printf("%d %d\n", apply(add, 2, 3), table[0](4, 5)); // 5 9
  return 0;
}
```

The program starts in `main`. With parameters, `int main(int argc, char **argv)`, it gets the program's arguments, and `argv[0]` is the file the program is in; `paramcount()` and `paramstr(i)` give the same without them. What an `int main()` returns is the program's exit status. If it returns 0 although a run-time error ended one of the program's threads, the status is 1; `exit(0)` gives 0 in any case.

### **Structs, unions, enums and `typedef`**

A `struct` groups variables of different types:

```c
struct Point {
  int x;
  int y;
};
struct Point p = {1, 2};
struct Point q = {.y = 5};
q.x = 10;
p = (struct Point){3, 4};
```

A struct is copied when it is assigned, passed or returned. The fields of a `union` share one place: what was stored in the one is read from it. An `enum` names whole numbers, and a variable of its type is an `int`. `typedef` gives a type another name:

```c
enum Color { RED, GREEN = 5, BLUE }; // 0, 5, 6
typedef struct Node {
  int value;
  struct Node *next;
} Node;
typedef unsigned long Count;
```

### **Pointers**

The language supports pointers using the `*` syntax.

* **Address-of operator (`&`):** Returns the memory address of a variable.
* **Dereference operator (`*`):** Accesses the value at a memory address.

**Example:**

```c
int x = 10;
int* p = &x;
*p = 20; // x is now 20
```

A pointer into an array can be moved and compared as in C: `p + 1`, `p++`, `q - p`, `p < q` and `p[i]`. It may not point before the array's first element. There are pointers to pointers (`int **pp`), and `void *` takes any.

`malloc(n * sizeof(int))`, `calloc`, `realloc` and `free` work as in C. What the memory holds is known from the pointer it is given to, or from what is copied into it. A use behind its end, or after `free`, is a run-time error and not a read of something else. `new(&p)` gives `p` a new struct or value to point to, and `dispose(&p)` frees it.

A `char*` points into a `char` array or a string, and `*p`, `p[i]` and `p++` read its bytes up to the 0 at the end:

```c
int count(char* s, char c) {
  int n = 0;
  while (*s) {
    if (*s++ == c) n++;
  }
  return n;
}
```

A `str` is not an array: its characters count from 1 (`s[1]`), and they have no address.

### **Preprocessor Directives**

* **`#import "file"`**, also written `import "file";`: uses the functions, structs and global variables of another source file. The file is found beside the one that imports it, or in the library folders. A file that is imported more than once is loaded once, and two files can import each other. Its macros stay its own.
* **`#include "file"`:** puts the file's text in place of the line. `#include <file>` is accepted and ignored, so a C program's standard headers can stay.
* **`#define NAME value`** and **`#define NAME(a, b) ...`:** macros as in C, with `#`, `##`, `...` and `__VA_ARGS__`, and `#undef`. `__FILE__` and `__LINE__` are there.
* **`#if`, `#ifdef`, `#ifndef`, `#elif`, `#else`, `#endif`:** conditional compilation, with C's expressions and `defined(NAME)` in `#if`.
* **`#error text`:** ends the compilation with the text.

### **C's library**

These can be used without their header, and a program that defines a function of one of these names keeps its own:

* `<stdio.h>`: `printf`, `fprintf`, `sprintf`, `snprintf`, `scanf`, `fscanf`, `sscanf`, `puts`, `putchar`, `putc`, `fputs`, `fputc`, `getchar`, `getc`, `fgetc`, `ungetc`, `fgets`, `fopen`, `fclose`, `fread`, `fwrite`, `fseek`, `ftell`, `rewind`, `feof`, `ferror`, `clearerr`, `fflush`, `perror`, `remove`, `rename`, with `FILE`, `stdin`, `stdout` and `stderr`.
* `<string.h>`: `strlen`, `strcpy`, `strncpy`, `strcat`, `strncat`, `strcmp`, `strncmp`, `strcasecmp`, `strncasecmp`, `strcoll`, `strnlen`, `strchr`, `strrchr`, `strstr`, `strspn`, `strcspn`, `strpbrk`, `strdup`, `strndup`, `strtok`, `strtok_r`, `strerror`, `memcpy`, `memmove`, `memset`, `memcmp`, `memchr`.
* `<stdlib.h>`: `malloc`, `calloc`, `realloc`, `free`, `atoi`, `atol`, `atoll`, `atof`, `strtol`, `strtoll`, `strtoul`, `strtoull`, `strtod`, `strtof`, `abs`, `labs`, `llabs`, `rand`, `srand`, `qsort`, `bsearch`, `exit`, `abort`, `getenv`.
* `<ctype.h>` whole, and of `<math.h>` the usual functions with `M_PI` and its like.
* `<limits.h>`, `<stdint.h>`, `<float.h>` and `<stdbool.h>`; `assert`, `errno` with its names (`ENOENT`, `ERANGE`), `time`, `clock` and `difftime`.

`fopen` gives `NULL` for a file it can't open when the program names the type `FILE`. In a program that keeps its files in `text` variables such a file ends the program, as before.

### **What C has and CLike does not**

The compiler refuses each of these with a message that names it: bit-fields, functions of the program's own with `...`, functions inside functions, arrays of pointers to arrays, functions that return a pointer to an array, `p++` on a pointer to a whole array, and casts that look at one type's memory as another's, such as `int *` to `char *`. For the same reason `memset` with a byte other than 0 needs memory whose type is known.

What works differently: `char` has no sign; dividing a real by 0 is a run-time error; a real is stored in an integer variable only through a cast; `static` names of two imported files must differ. Of C's library `atexit`, `localtime` and what else uses a `struct tm` are missing.

### **Threading and Synchronization**

The language provides lightweight concurrency and mutex primitives through the following built-ins:

* `spawn` – starts a new thread executing a parameterless function and pushes its integer thread identifier.
* `join` – waits for the thread with the given identifier to finish execution. A run-time error in a thread ends that thread only: the message is printed, `main` goes on, and the program ends with status 1. `WaitForThread(tid)` waits as `join` does and gives 1 for such a thread, otherwise 0.
* `mutex` – creates a standard mutex and pushes its integer identifier.
* `rcmutex` – creates a recursive mutex and pushes its identifier.
* `lock` – pops a mutex identifier and blocks until it is acquired.
* `unlock` – releases the mutex whose identifier is on top of the stack.
* `destroy` – pops a mutex identifier and permanently frees the mutex.
* `getcurrentthreadid()` – the calling thread's id (the main thread's is 0); `threadswitch()` lets other threads run.
* Atomic steps on an `int` or `long` variable, shared with Free Pascal's names: `interlockedincrement(n)` and `interlockeddecrement(n)` (the new value), `interlockedexchange(n, v)`, `interlockedexchangeadd(n, d)` (the old value) and `interlockedcompareexchange(n, v, expected)` (stores `v` only if `n` equals `expected`; the old value), and each with a `64` suffix. Pass the variable itself; no `&` is needed and no mutex.

Example:

```c
int tid = spawn worker();
join tid;
```

### **Built-in Functions**

The C-like front end has access to the rich set of built-in functions provided by the PSCAL VM, including file I/O, string manipulation, mathematical functions, and more. C's own library is described above.

Strings are edited with functions that return a new string; positions count from 1, as in `copy` and `pos`, and are clipped to the string:

| Function | Result |
| :--- | :--- |
| `strinsert(s, pos, t)` | `s` with `t` put before position `pos` (past the end appends) |
| `strdelete(s, pos, n)` | `s` without the `n` characters from position `pos` |

`readln(x)` reads one line of standard input into its variables, as many as there are: a `str` takes the rest of the line as it is, blanks included, and a number the next one on the line. With a `text` file first, as in `readln(f, s)`, it reads from that file. `scanf(x)` does the same and skips the blanks before a word. `eof()` is true at the end of standard input, and `eof(f)` at the end of a file.

`remove(path)` deletes a file or an empty folder, and `rename(from, to)` gives one another name. As in C they return 0, or -1 if that didn't work; `strerror(ioresult())` then says why. With a `text` variable in place of the path they delete or rename the file it is assigned to and return nothing.

`getenv(name)` reads an environment variable and `realtimeclock()` gives the time in seconds, for measuring how long something takes.

`systeminfo()` describes the machine as `key=value` lines: the OS and architecture, CPU counts, kinds and speeds, memory, NUMA nodes and GPUs. `systeminfo("cpu.logical")` returns one value as a string, `""` for a key the machine does not have, so a program can size its work to the machine. The keys are listed in pscal-core's `docs/pscal_vm_builtins.md`, and `examples/base/SystemInfoDemo` turns them into a work plan. `--deny sys` refuses it.

Also shared with Pascal (Free Pascal's names and meanings):

| Function | Result |
| :--- | :--- |
| `pred(x)` | the value before `x` (as `succ` gives the one after) |
| `frac(x)` | the fractional part of a real, `x - trunc(x)` |
| `hexstr(n, digits)`, `binstr(n, digits)` | the low `digits` digits of `n` in base 16 (upper case) or 2, zero-padded |
| `popcnt(n)` | the number of 1 bits, at `n`'s own width |
| `roldword(n, k)`, `rordword(n, k)` (also `byte`, `word`, `qword`) | rotate left or right by `k` bits (1 when omitted) at that width |
| `bsfdword(n)`, `bsrdword(n)` (also `byte`, `word`, `qword`) | the index of the lowest or highest 1 bit, 255 when `n` is 0 |
| `swapendian(n)` | `n` with its bytes reversed, at its own width |
| `assert(cond [, message])` | ends the program with status 227 and the message (or "Assertion failed") and line on stderr when `cond` is 0 or false |

When PSCAL is built with SDL support (`-DSDL=ON`), clike programs can also call the SDL graphics and audio helpers. This includes the 3D routines `initgraph3d`, `glswapwindow`, `glsetswapinterval`, and a suite of fixed-function helpers (`glclearcolor`, `glclear`, `glcleardepth`, `glmatrixmode`, `glloadidentity`, `gltranslatef`, `glrotatef`, `glscalef`, `glbegin`/`glend`, `glcolor3f`, `glcolor4f`, `glnormal3f`, `gllinewidth`, `gldepthmask`, `gldepthfunc`, `glenable`/`gldisable`, `glcullface`, `glshademodel`, `gllightfv`, `glmaterialfv`, `glmaterialf`, `glcolormaterial`, `glblendfunc`, `glvertex3f`, `glviewport`, `gldepthtest`, ...). A minimal render loop looks like:

Use `glcullface("back")` (or `"front"`, `"front_and_back"`, or a numeric `GLenum`) to select which faces are discarded during rasterization.

```c
#ifdef SDL_ENABLED
int main() {
  int vsync_on = 1;
  initgraph3d(640, 480, "Swap Demo", 24, 8);
  glviewport(0, 0, 640, 480);
  glcleardepth(1.0);
  gldepthtest(1);
  gldepthfunc("lequal");
  gldepthmask(1);
  glsetswapinterval(1);

  for (int frame = 0; frame < 600; frame = frame + 1) {
    glclearcolor(0.1, 0.1, 0.15, 1.0);
    glclear();

    glmatrixmode("modelview");
    glloadidentity();
    glrotatef(frame * 0.5, 0.0, 1.0, 0.0);

    glbegin("triangles");
      glcolor3f(1.0, 0.0, 0.0);
      glvertex3f(0.0, 0.5, 0.0);
      glcolor3f(0.0, 1.0, 0.0);
      glvertex3f(-0.5, -0.5, 0.0);
      glcolor3f(0.0, 0.0, 1.0);
      glvertex3f(0.5, -0.5, 0.0);
    glend();

    if (frame > 0 && frame % 120 == 0) {
      vsync_on = !vsync_on;
      glsetswapinterval(vsync_on ? 1 : 0);
    }
    glswapwindow();
    graphloop(1);
  }

  closegraph3d();
  return 0;
}
#endif
```

For a fuller walkthrough that renders a shaded, rotating cube with depth
testing, matrix manipulation, and swap-interval toggling, refer to
`Examples/clike/sdl/smoke`.

### **Limits**

A program that goes beyond one of these gets an error that says so.

* Expressions, statements and declarators may stand inside one another as deep
  as the compiler's stack allows: some thousand levels, never more than 12,000
  (`the program is nested too deeply`).
* Structs may hold one another by value 256 levels deep.
* One array holds at most 16,777,216 elements (268,435,456 when they are of type
  `byte`), arrays inside one another, or in structs, 134,217,728 in all.
* Whole-number constants wrap around as the program's own arithmetic does. A
  constant that divides by zero (`const int Z = 5 / 0;`) stops the program when
  it is reached, with exit status 1.

### **Example Code**

Here is a simple "Hello, World!" program to demonstrate the language's syntax:

```c
int main() {
  printf("Hello, World!\n");
  return 0;
}
```

 This example uses the `printf` built-in function to print a string to the console.
