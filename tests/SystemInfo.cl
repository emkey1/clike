// systeminfo(): key=value lines; systeminfo(key): one value. The values are the
// machine's, so this checks only how they fit together.
int main() {
    str all = systeminfo();
    int logical = atoi(systeminfo("cpu.logical"));
    int physical = atoi(systeminfo("cpu.physical"));
    int perf = atoi(systeminfo("cpu.performance"));
    int eff = atoi(systeminfo("cpu.efficiency"));
    printf("%d %d %d %d\n", strlen(all) > 0, physical >= 1 && logical >= physical,
           perf >= 1, perf + eff == physical);
    printf("[%s]\n", systeminfo("no.such.key"));
    return 0;
}
