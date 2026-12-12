// Free Pascal routines CLike shares (build 35): pred, frac, hexstr, binstr,
// the bit routines, assert, the thread helpers, and C's strcmp, strcasecmp
// and strerror over CompareStr, CompareText and SysErrorMessage.
long workerId;

void worker() {
    workerId = getcurrentthreadid();
    threadswitch();
}

int main() {
    printf("pred %d\n", pred(10));
    printf("frac %.2f\n", frac(3.75));
    printf("hexstr %s binstr %s\n", hexstr(255, 4), binstr(5, 8));
    printf("popcnt %d\n", popcnt(255));
    printf("rol %d ror %d\n", roldword(1, 4), rordword(16, 4));
    printf("bsf %d bsr %d none %d\n", bsfdword(8), bsrqword(1024), bsfdword(0));
    printf("swapendian %d\n", swapendian(1));
    assert(2 > 1);
    assert(2 > 1, "two is more than one");
    printf("strcmp %d %d %d\n", strcmp("abc", "abc") == 0, strcmp("abc", "abd") < 0, strcmp("b", "a") > 0);
    printf("strcasecmp %d\n", strcasecmp("Hello", "hELLO") == 0);
    printf("strerror %s\n", strerror(2));
    int t = spawn worker();
    join t;
    printf("worker id differs %d\n", workerId != getcurrentthreadid());
    return 0;
}
