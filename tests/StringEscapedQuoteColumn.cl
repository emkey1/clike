// An error after a string with escaped quotes names the right column.
void foo() {}

int main() {
    printf("a \"b\" c\\"); printf("%c", '\''); int x = foo();
    return 0;
}
