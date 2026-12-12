struct Slot { int k; };

int main() {
    int v[10];
    struct Slot* a;
    new(&a);
    a->k = 3;
    v[a->k] = 11;
    v[a->k + 1] = 22;
    printf("%d %d\n", v[3], v[4]);
    printf("%d\n", v[a->k] + v[a->k + 1]);
    return 0;
}
