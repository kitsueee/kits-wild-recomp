// lfs/stfs must pass every 32-bit pattern through unchanged, including signaling NaNs
// (games copy packed data through float registers). Synthetic data only.
#include "ppc_context.h"
#include <cstdio>
int main() {
    alignas(8) static uint8_t mem[64];
    uint8_t* base = mem;
    uint32_t cases[] = {0x7F812345u, 0xFFA00001u, 0x7FC00000u, 0x3F800000u, 0x00000001u, 0x80000000u, 0xFF800000u, 0x6A5B5C15u};
    int bad = 0;
    for (uint32_t c : cases) {
        PPC_STORE_U32(0, c);
        double d = ppcLoadF32(base, 0);      // lfs
        ppcStoreF32(base, 4, d);            // stfs
        uint32_t out = PPC_LOAD_U32(4);
        printf("%08X -> %08X %s\n", c, out, out == c ? "ok" : "CHANGED");
        bad += out != c;
    }
    // ordinary maths still works on loaded values
    PPC_STORE_U32(0, 0x40400000u); // 3.0f
    printf("3.0f loads as %g\n", ppcLoadF32(base, 0));
    return bad;
}
