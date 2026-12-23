// A backslash in a string takes the next character with it: \" is a quote in
// the value, \\ is a backslash and the quote after it ends the string.
int main() {
    printf("a \"b\" c\n");
    printf("\"whole\"\n");

    str quote = "\"";
    str slash = "\\";
    str both = "\\\"";
    printf("%s %d\n", quote, length(quote));
    printf("%s %d\n", slash, length(slash));
    printf("%s %d\n", both, length(both));

    // Two strings on a line, the first ending in a backslash.
    printf("%s%s\n", "ends in \\", " | next");

    // Joined literals, and comment marks after an escaped quote.
    printf("one \"" "two\" " "three\\" "\n");
    printf("\" // not a comment \" /* nor this */\n");

    // Character literals agree.
    char single = '\'';
    char back = '\\';
    char plain = '"';
    char escaped = '\"';
    printf("%c%c%c%c\n", single, back, plain, escaped);
    printf("%d %d %d %d\n", '\'', '\\', '"', '\"');
    if (quote[1] == '"' && slash[1] == '\\') printf("same\n");
    return 0;
}
