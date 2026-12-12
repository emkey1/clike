// Free Pascal's BeginThread and critical-section routines are Pascal's own:
// in CLike an undeclared call to one is an error, never a builtin.
int main() {
    int cs = 0;
    initcriticalsection(cs);
    printf("not reached\n");
    return 0;
}
