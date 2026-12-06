// Out-of-bounds std::vector::operator[] probe for D00 T01 section 10.
// Under _LIBCPP_HARDENING_MODE_FAST this must trap with STATUS_ILLEGAL_INSTRUCTION (0xC000001D).
#include <cstdio>
#include <vector>

int main() {
    volatile std::size_t idx = 8;
    std::vector<int> values = {10, 20};
    int v = values[idx];
    std::printf("UNEXPECTED_NO_TRAP %d\n", v);
    return 0;
}
