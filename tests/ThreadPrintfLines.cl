// Each printf comes out whole, whatever other threads print: five of them write to one file, and
// every line of it must be one call's.
text f;

void writes() {
    for (int i = 0; i < 2000; i++) {
        fprintf(f, "<%d %s %d %.1f>\n", i, "in the middle", i * 2, 1.5);
    }
}

int main() {
    str name = "clike_thread_printf_lines.tmp";
    str line;
    int lines = 0;
    int whole = 0;
    assign(f, name);
    rewrite(f);
    int a = spawn writes();
    int b = spawn writes();
    int c = spawn writes();
    int d = spawn writes();
    writes();
    join a;
    join b;
    join c;
    join d;
    close(f);
    reset(f);
    while (!eof(f)) {
        readln(f, line);
        lines++;
        int at = pos(" ", line);
        int n = atoi(copy(line, 2, at - 2));
        if (line == "<" + inttostr(n) + " in the middle " + inttostr(n * 2) + " 1.5>") {
            whole++;
        }
    }
    close(f);
    erase(f);
    printf("%d lines, %d whole\n", lines, whole);
    return 0;
}
