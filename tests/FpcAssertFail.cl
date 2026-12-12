// A false assert ends the program with status 227 and its message.
int main() {
    printf("before\n");
    assert(1 > 2, "one is not more than two");
    printf("not reached\n");
    return 0;
}
