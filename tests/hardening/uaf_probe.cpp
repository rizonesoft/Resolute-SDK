// Heap use-after-free probe for D00 T01 section 11.
// Under RESOLUTE_SANITIZE=address this must exit nonzero and report
// "AddressSanitizer: heap-use-after-free".
#include <cstdio>

int main() {
    int* p = new int(42);
    volatile int* vp = p;
    delete p;
    int v = *vp;
    std::printf("UNEXPECTED_NO_ASAN %d\n", v);
    return 0;
}
