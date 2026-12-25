# C-Like Language Specification

### **Introduction and Design Philosophy**

This document specifies the C-like language, a front end for the PSCAL virtual machine (VM). The language is designed to offer a familiar, C-style syntax for developers, while compiling down to the same bytecode as the Pascal front end. This allows for a choice of syntactic flavors while targeting a single, unified runtime environment.

The language is strongly typed and supports a range of features common to C and other structured programming languages, including pointers, structs, and a rich set of control flow statements.

### **Lexical Structure**

#### **Comments**

* **Single-line comments:** Start with `//` and extend to the end of the line.
* **Multi-line comments:** Start with `/*` and end with `*/`. These cannot be nested.

#### **Keywords**

The following are reserved keywords and cannot be used as identifiers:

* `int`, `long`, `void`, `float`, `double`
* the combinations `long double`, `long long`
* `str`, `text`, `mstream`, `char`, `byte`
* `if`, `else`, `while`, `for`, `do`, `switch`, `case`, `default`
* `struct`, `enum`, `const`
* `break`, `continue`, `return`
* `import`

#### **Identifiers**

Identifiers are used for the names of variables, functions, and user-defined types. They must begin with a letter or an underscore (`_`) and can be followed by any number of letters, digits, or underscores.

#### **Literals**

* **Integer Literals:** Can be decimal (e.g., `123`) or hexadecimal (e.g., `0x7B`).
  Unsuffixed integer literals are interpreted as 64-bit signed values.
* **Floating-Point Literals:** Written with a decimal point (e.g., `3.14`).
* **Character Literals:** Enclosed in single quotes (e.g., `'a'`). They support standard C-style escape sequences (`\n`, `\r`, `\t`, `\\`, `\'`).
* **String Literals:** Enclosed in double quotes (e.g., `"hello"`). They support the same escape sequences, with `\"` for a double quote (e.g., `"say \"hi\""`).

### **Data Types**

The language supports a variety of built-in data types:

| Keyword | VM Type | Description |
| :--- | :--- | :--- |
| `int` | `TYPE_INT32` | 32-bit signed integer. |
| `long`, `long long` | `TYPE_INT64` | 64-bit signed integer. |
| `float` | `TYPE_FLOAT` | 32-bit floating-point number. |
| `double` | `TYPE_DOUBLE` | 64-bit floating-point number. |
| `long double` | `TYPE_LONG_DOUBLE` | Extended precision floating-point number. |
| `char` | `TYPE_CHAR` | Unicode code point. |
| `byte` | `TYPE_BYTE` | 8-bit unsigned integer. |
| `str` | `TYPE_STRING` | Dynamic-length string. |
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

#### **Constant Declarations**

Constants can be declared using the `const` keyword. Their values must be known at compile time.

```c
const int MAX_SIZE = 100;
```

### **Expressions and Operators**

The language supports a standard set of operators with C-like precedence.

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
| 14 | `=` `+=` `-=` `*=` `/=` `%=` `&=` `|=` `<<=` `>>=` | Right-to-left |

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
* **`break` and `continue`:** Used to alter the flow of loops and `switch` statements.
* **`return`:** Returns a value from a function.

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

### **Structs**

Structs are user-defined data types that group together variables of different data types.

```c
struct MyStruct {
  int x;
  float y;
};
```

You can then declare variables of this new type:

```c
struct MyStruct s;
s.x = 10;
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

### **Preprocessor Directives**

* **`#import`:** Includes another source file.
* **`#ifdef`, `#ifndef`, `#else`, `#elif`, `#endif`:** For conditional compilation based on whether a symbol is defined.

### **Threading and Synchronization**

The language provides lightweight concurrency and mutex primitives through the following built-ins:

* `spawn` – starts a new thread executing a parameterless function and pushes its integer thread identifier.
* `join` – waits for the thread with the given identifier to finish execution.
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

The C-like front end has access to the rich set of built-in functions provided by the PSCAL VM, including file I/O, string manipulation, mathematical functions, and more. Some common C library functions are also mapped to their Pascal equivalents (e.g., `strlen` is mapped to `length`).

Strings are edited with functions that return a new string; positions count from 1, as in `copy` and `pos`, and are clipped to the string:

| Function | Result |
| :--- | :--- |
| `strinsert(s, pos, t)` | `s` with `t` put before position `pos` (past the end appends) |
| `strdelete(s, pos, n)` | `s` without the `n` characters from position `pos` |

`getenv(name)` reads an environment variable and `realtimeclock()` gives the time in seconds, for measuring how long something takes.

`systeminfo()` describes the machine as `key=value` lines: the OS and architecture, CPU counts, kinds and speeds, memory, NUMA nodes and GPUs. `systeminfo("cpu.logical")` returns one value as a string, `""` for a key the machine does not have, so a program can size its work to the machine. The keys are listed in pscal-core's `docs/pscal_vm_builtins.md`, and `examples/base/SystemInfoDemo` turns them into a work plan. `--deny sys` refuses it.

C's string comparisons and error text: `strcmp(a, b)` and `strcasecmp(a, b)` (the latter ignoring case) return a negative number, 0 or a positive number as `a` sorts before, equal to or after `b`, and `strerror(code)` gives the text of an `errno` value. A program that defines its own `strcmp`, `strlen` or other C name keeps it.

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

### **Example Code**

Here is a simple "Hello, World!" program to demonstrate the language's syntax:

```c
int main() {
  printf("Hello, World!\n");
  return 0;
}
```

 This example uses the `printf` built-in function to print a string to the console.
