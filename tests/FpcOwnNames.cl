// A program's own routine keeps a name the VM has as a builtin: names CLike
// now shares (popcnt, strcmp), names it does not (hi, concat), and Free
// Pascal's compiler-lowered thread names (beginthread, initcriticalsection).
int popcnt(int x) { return 100 + x; }
int strcmp(int a, int b) { return a - b; }
int hi(int x) { return x * 2; }
int concat(int a, int b) { return a * 10 + b; }
int beginthread(int x) { return x + 1; }
int initcriticalsection(int x) { return x - 1; }

int main() {
    printf("%d %d %d %d %d %d\n", popcnt(1), strcmp(5, 3), hi(4), concat(1, 2),
           beginthread(41), initcriticalsection(43));
    return 0;
}
