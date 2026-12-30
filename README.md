# clike

**CLike** is a C-like programming language front end for the **PSCAL** VM. CLike
parses C-style syntax into the shared PSCAL AST, which the shared bytecode
compiler lowers and the PSCAL VM runs.

CLike carries no VM or code generator of its own. It builds against
[`pscal-core`](https://github.com/emkey1/pscal-core), pulled in automatically via
CMake `FetchContent`, so building this repo on its own fetches and builds the
shared core too.

The dependency chain is **clike -> pscal-core**, wired automatically through
CMake `FetchContent`.

## Build

```sh
cmake -S . -B build      # fetches pscal-core and builds clike
cmake --build build -j
./build/clike --no-cache program.cl
```

A plain configure gives `RelWithDebInfo` (`-O2 -g`). Pass
`-DCMAKE_BUILD_TYPE=Debug` for a debugger or a sanitizer, or `Release` for `-O3`
with no debug info. A build directory keeps the type it was first configured
with.

## Install

```sh
cmake --install build --prefix /usr/local
```

This puts the `clike` binary in `<prefix>/bin`, its library modules in
`<prefix>/lib/clike`, the example programs in
`<prefix>/share/clike/examples`, and the language docs in
`<prefix>/share/doc/clike`. The fetched dependency (pscal-core) declares no
install rules, so only CLike's own artifacts are installed.

## Running programs

```sh
clike prog.cl                 # compile (cached) and run
clike --native prog.cl        # translate to C, compile, run that
clike --bundle prog.cl -o prog   # one executable, the bytecode inside
clike --build prog.cl -o prog    # one executable, the C translation inside
```

- `--no-cache` compiles fresh and neither reads nor writes the bytecode cache
  (`~/.pscal/bc_cache`); `--prune-cache` removes entries whose source is gone.
- `-O0` turns off the compiler's and the VM's optimizations (debugging, A/B
  timing) and implies `--no-cache`. They are on by default: the VM fuses
  common instruction runs into 43 superinstructions when a program loads,
  takes fast paths for loops and element access, and keeps small records on
  a per-thread free list.
- `--native` translates the program to C, compiles it with the system C
  compiler (`$PSCAL_CC`, else `$CC`, else `cc`) and runs that, cached in
  `~/.pscal/native_cache`. If a step fails it runs in the VM, with a notice.
  It needs the VM's headers, which the umbrella build of
  [PSCAL](https://github.com/emkey1/pscal) provides and installs to
  `<prefix>/lib/pscal-native`; a build of this repository alone runs the
  program in the VM.
- `--bundle` writes a copy of the `clike` binary with the bytecode appended,
  instead of running it. The copy needs no compiler and no library modules at run
  time, and takes the program's arguments. `--build` also puts in the
  program translated to C (a C compiler is needed to build it, not to run it;
  no `-O0` yet). This is for distribution, not source protection: strings in
  the program stay readable. On macOS the appended data leaves the code
  signature invalid under strict checks; the file runs, but it cannot be
  re-signed or notarized. Not available in the iOS app. See
  [bundled executables](https://github.com/emkey1/pscal/blob/main/Docs/bundled_executables.md).
- `--deny LIST` refuses builtins of these effect classes: `io`, `net`,
  `proc`, `clock`, `random`, `ext`, `sys`, `all`; a refused call stops the
  program with one line naming it. `--fx-record FILE` and `--fx-replay FILE`
  record the results of effectful builtins and replay them.
- `--explore=FILE` writes every step of the compile (tokens, trees, bytecode)
  as JSON and exits; `--step=FILE` and `--step-from=FILE` run the program one
  stop at a time, writing the VM's state as JSON (see pscal-core's
  `src/vm/step.h`).
- `--dump-ast-json`, `--dump-bytecode`, `--dump-bytecode-only` and
  `--vm-trace-head=N` show the tree, the bytecode or the first N instructions.
- `--ext FILE` loads more built-in functions from a shared library, and
  `--dump-ext-builtins` lists the optional ones that this build has.
- `--verbose` says whether the program was compiled or its kept bytecode used.
- With `PSCAL_VM_DUMP=1` in the environment, a run-time error also shows the
  VM's state: the instructions before it, and the stack.
- `--emit-bytecode FILE` writes the bytecode to FILE, for `pscalvm`, and doesn't run it.

`-h` or `--help` prints every option, and `-v` or `--version` the version.

## Test

The `.cl` conformance corpus lives in [`tests/`](tests/) and runs under CTest:

```sh
ctest --test-dir build --output-on-failure
```

You can also run it directly against any binary by pointing `CLIKE_BIN` at it
(this is how the umbrella build exercises the same corpus):

```sh
CLIKE_BIN=./build/clike tests/run.sh
```

The minimal build ships graphics, SQLite, and networking builtins OFF, so the
corpus skips the fixtures that need them; a full build with those features
enabled runs the complete set. Network fixtures additionally require
`RUN_NET_TESTS=1`.

## Examples

Runnable programs live in [`examples/`](examples/), from `base/hello` through the
SDL demos under `sdl/`:

```sh
./build/clike --no-cache examples/base/hello
./build/clike --no-cache examples/base/fibonacci_native
```

## Docs

In-depth language documentation is in [`docs/`](docs/):

- [`clike_overview.md`](docs/clike_overview.md): a short tour of the language
- [`clike_language_reference.md`](docs/clike_language_reference.md): the full language reference
- [`clike_tutorial.md`](docs/clike_tutorial.md): a worked tutorial
- [`clike_repl_tutorial.md`](docs/clike_repl_tutorial.md): using the interactive REPL
- [`clike_tiny_compiler.md`](docs/clike_tiny_compiler.md): the tiny self-hosting compiler walkthrough

## History

Extracted from the PSCAL monorepo (emkey1/pscal) with full per-file history
preserved.
