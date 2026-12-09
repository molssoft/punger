// Functions with known behaviour, to check the IR export against. Build: tests\build_samples.bat
// Each function notes what the argument recovery should report (Windows x64: rcx rdx r8 r9, then stack).
#define EXPORT __declspec(dllexport)

EXPORT int no_args(void) { return 42; }                                    // args: none
EXPORT int one_arg(int a) { return a + 1; }                                // rcx
EXPORT int two_args(int a, int b) { return a * 2 + b; }                    // rcx rdx
EXPORT int unused_third(int a, int b, int c, int d) { return a + b + d; }  // rcx rdx r8(unused) r9
EXPORT int five_args(int a, int b, int c, int d, int e) { return a + b + c + d + e; }  // rcx rdx r8 r9 [entry_rsp+0x28]
EXPORT int six_args(int a, int b, int c, int d, int e, int f) { return e * f + a; }    // ... [+0x28] [+0x30]
EXPORT int byte_args(char a, char b, char c) { return a + b + c; }         // rcx rdx r8  (r8b read: checks byte register numbering)
EXPORT int sil_dil(char* p, char c, long n) {                              // rcx rdx r8, loop with byte stores
    volatile char* q = p;  // volatile: keep the loop from turning into a memset call
    for (long i = 0; i < n; ++i) q[i] = c;
    return (int)n;
}
EXPORT int sum_array(const int* p, int n) {                                // rcx rdx, loop
    int s = 0;
    for (int i = 0; i < n; ++i) s += p[i];
    return s;
}
EXPORT int max3(int a, int b, int c) {                                     // rcx rdx r8, compares and branches
    int m = a;
    if (b > m) m = b;
    if (c > m) m = c;
    return m;
}
EXPORT long divide(long a, long b) { return b ? a / b : 0; }               // rcx rdx, cqo / idiv (not lifted yet)
EXPORT int calls_other(int a) { return two_args(a, a) + one_arg(a); }      // rcx, two direct calls
EXPORT int switcher(int x) {                                               // rcx, jump table probably
    switch (x) {
        case 0: return 10; case 1: return 21; case 2: return 33; case 3: return 47;
        case 4: return 52; case 5: return 68; default: return -1;
    }
}
EXPORT void store_through(int* out, int v) { *out = v; }                   // rcx rdx
EXPORT int stack_local(int a) {                                            // rcx, uses a stack local
    volatile int arr[4] = {a, a + 1, a + 2, a + 3};
    return arr[a & 3];
}
