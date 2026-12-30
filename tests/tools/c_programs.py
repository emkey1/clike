#!/usr/bin/env python3
"""Runs the small C programs of a text file with CLike and compares what they do.

A file holds one section per program:

    ## what it is about
    the program
    === or === exit 3
    what it writes to stdout

A program CLike must refuse ends in `=== refused` and a text its message has to contain. A program of
several files has a line `--- name.cl` before each of them, and main.cl is the one that runs. One that
needs the network is left out where CLike was built without libcurl.

usage: c_programs.py CLIKE FILE... [--ways vm,cache,bundle,native,build] [--cc COMPILER [--update]]

--ways   how to run them: in the VM (the default), from the cache, as the one file that --bundle
         writes, translated to C with --native, and as a program made with --build. The last two need
         a C compiler.
--cc     compares the expected output with what a C compiler's program writes, instead of running CLike.
         --update stores it in the file. `char` is unsigned in CLike, so it is here as well.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile

NO_NETWORK = "this build omits libcurl-based networking"
C_START = """#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
typedef uint8_t byte, uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;
typedef uint64_t uint64;
#line 1
"""


class Program:
    def __init__(self, name, text):
        self.name = name
        source, mark, rest = re.split(r"^(===.*)\n", text, maxsplit=1, flags=re.M)
        self.output = rest[:-1] if rest == "\n" or rest.endswith("\n\n") else rest  # The empty line between two sections
        words = mark.split()
        self.refused = words[1:] == ["refused"]
        self.status = int(words[2]) if words[1:2] == ["exit"] else 0
        parts = re.split(r"^--- (\S+)\n", source, flags=re.M)
        self.files = dict(zip(parts[1::2], parts[2::2])) if len(parts) > 1 else {"main.cl": source}
        self.source = source
        self.left_out = False

    def text(self):
        mark = "=== refused" if self.refused else "=== exit %d" % self.status if self.status else "==="
        return "## %s\n%s%s\n%s\n" % (self.name, self.source, mark, self.output)


def read_programs(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    start, *sections = re.split(r"^## ", text, flags=re.M)
    return start, [Program(*section.split("\n", 1)) for section in sections]


def run(command, folder, env):
    try:
        r = subprocess.run(command, cwd=folder, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=120)
    except subprocess.TimeoutExpired:
        return "a timeout", "", ""
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def with_clike(program, folder, env, args):
    ways = {
        "vm": [["--no-cache", "main.cl"]],
        "cache": [["main.cl"], ["main.cl"]],
        "native": [["--native", "--no-cache", "main.cl"]],
        "bundle": [["--bundle", "-o", "main", "main.cl"]],
        "build": [["--build", "-o", "main", "main.cl"]],
    }
    for way in args.ways.split(","):
        for command in ways[way]:
            status, out, err = run([args.clike] + command, folder, env)
            if way in ("bundle", "build") and status == 0:
                status, out, err = run([os.path.join(folder, "main")], folder, env)
        if way == "bundle" and "--bundle is not available" in err:
            continue
        if NO_NETWORK in err:
            program.left_out = True
        elif program.refused:
            if status == 0 or program.output.strip() not in err:
                yield "%s: expected a refusal with\n%s\n    got status %s and\n%s" % (way, program.output.strip(), status, out + err)
        elif (status, out) != (program.status, program.output) or err:
            yield "%s: expected status %d and\n%s\n    got status %s and\n%s" % (way, program.status, program.output, status, out + err)


def with_compiler(program, folder, env, args):
    if program.refused or len(program.files) > 1:
        return
    with open(os.path.join(folder, "main.c"), "w", encoding="utf-8") as f:
        f.write(C_START + program.source)
    status, out, err = run([args.cc, "-w", "-fwrapv", "-funsigned-char", "-o", "main", "main.c", "-lm"], folder, env)
    if status == 0:
        status, out, err = run([os.path.join(folder, "main")], folder, env)
    elif args.update:
        raise SystemExit("%s does not compile:\n%s" % (program.name, err))
    if (status, out) != (program.status, program.output):
        yield "expected status %d and\n%s\n    %s gives status %s and\n%s" % (program.status, program.output, args.cc, status, out + err)
        if args.update:
            if out and not out.endswith("\n"):
                raise SystemExit("%s: what it writes has to end with a line end" % program.name)
            program.status, program.output = status, out


def check(program, args):
    folder = tempfile.mkdtemp(prefix="clike-c-")
    try:
        for name, text in program.files.items():
            path = os.path.join(folder, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
        env = dict(os.environ, HOME=folder)
        return list((with_compiler if args.cc else with_clike)(program, folder, env, args))
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.add_argument("clike")
    parser.add_argument("files", nargs="+")
    parser.add_argument("--ways", default="vm")
    parser.add_argument("--cc")
    parser.add_argument("--update", action="store_true")
    args = parser.parse_args()
    args.clike = os.path.abspath(args.clike)
    count = failed = left_out = 0
    with concurrent.futures.ThreadPoolExecutor(min(16, os.cpu_count() or 2)) as pool:
        for path in args.files:
            start, programs = read_programs(path)
            for program, problems in zip(programs, pool.map(lambda p: check(p, args), programs)):
                count += 1
                failed += bool(problems)
                left_out += program.left_out
                for problem in problems:
                    print("%s: %s\n  %s" % (os.path.basename(path), program.name, problem))
            if args.update:
                with open(path, "w", encoding="utf-8") as f:
                    f.write(start + "".join(p.text() for p in programs))
    print("%d programs, %d failed%s" % (count, failed, ", %d left out without a network" % left_out if left_out else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
