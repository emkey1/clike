// readln gives a line as it is, scanf skips the blanks before a word as C's does,
// and eof() is about standard input.
int main() {
    str s;
    int n;
    char c;
    readln(s);
    printf("[%s]\n", s);
    readln(n, s);
    printf("%d[%s]\n", n, s);
    readln(c);
    printf("[%c]\n", c);
    scanf(s);
    printf("[%s]\n", s);
    scanf(n, s);
    printf("%d[%s]\n", n, s);
    text f;
    assign(f, "/tmp/pscal_clike_readlines.txt");
    rewrite(f);
    while (!eof()) {
        readln(s);
        fprintf(f, "%s\n", s);
    }
    close(f);
    reset(f);
    while (!eof(f)) {
        readln(f, s);
        printf("[%s]\n", s);
    }
    close(f);
    remove(f);
    return 0;
}
