// The Interlocked atomics from two threads, as a statement and as a value.
int counter;

void worker() {
    for (int i = 0; i < 1000; i++) {
        interlockedincrement(counter);
    }
}

int main() {
    counter = 0;
    int a = spawn worker();
    int b = spawn worker();
    join a;
    join b;
    printf("counter %d\n", counter);
    int before = interlockedexchangeadd(counter, 5);
    printf("before %d after %d\n", before, counter);
    int old = interlockedcompareexchange(counter, 1, 2005);
    printf("old %d now %d\n", old, counter);
    printf("dec %d\n", interlockeddecrement(counter));
    return 0;
}
