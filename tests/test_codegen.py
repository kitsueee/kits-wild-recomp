"""End-to-end codegen test: assemble small functions, recompile them, compile with a
minimal runtime, run, and compare against values a real Espresso would produce.
Usage: python test_codegen.py <cafe-recomp> <runtime-include-dir>"""
import os, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
from rpxbuild import *

T = 0x02000000
funcs = {}
code = []
def func(name, body):
    funcs[name] = T + 4 * len(code)
    code.extend(body)

# F_arith: carry, rotate, shifts
func("arith", [
    li(3, -1),            # r3 = 0xFFFFFFFF
    addic(4, 3, 1),       # r4 = 0, CA = 1
    adde(5, 3, 3),        # r5 = 0xFFFFFFFF + 0xFFFFFFFF + 1 = 0xFFFFFFFF, CA = 1
    subfic(6, 3, 0),      # r6 = 0 - (-1) = 1, CA = 0
    rlwinm(7, 3, 4, 24, 31),  # r7 = 0xFF
    addis(8, 0, -0x8000), # r8 = 0x80000000
    srawi(9, 8, 4),       # r9 = 0xF8000000, CA = 0
    li(10, -7),
    srawi(11, 10, 1),     # r11 = -4, CA = 1
    cntlzw(12, 7),        # r12 = 24
    BLR])
# F_loop: CTR loop -> r3 = 30
func("loop", [li(3, 0), li(4, 10), mtctr(4), addi(3, 3, 3), bdnz(-4), BLR])
# F_call: calls loop, adds 1 -> 31
func("call", [0, addi(3, 3, 1), BLR])   # placeholder for bl
code[(funcs["call"] - T) // 4] = bl(funcs["loop"] - funcs["call"])
# F_branch: signed compare + conditional branch + divide/multiply-high
func("branch", [
    li(4, 0xAA), li(3, 5), cmpwi(0, 3, 7),
    blt(8),               # 5 < 7 -> skip next
    li(4, 1),
    li(5, 2),
    li(6, -7), li(7, 2), divw(8, 6, 7),   # r8 = -3
    li(9, -1), mulhwu(10, 9, 9),          # r10 = 0xFFFFFFFE
    BLR])
# F_ps: paired singles on data at 0x10000000 = [1.5, 2.25, 4.0, 8.0]
func("ps", [
    addis(3, 0, 0x1000),
    psq_l(1, 3, 0), psq_l(2, 3, 8),
    ps_add(3, 1, 2),          # (5.5, 10.25)
    ps_merge10(4, 3, 1),      # (10.25, 1.5)
    ps_sum0(5, 1, 2, 3),      # (1.5 + 8.0, 10.25) = (9.5, 10.25)
    ps_madd(6, 1, 2, 3),      # (1.5*4+5.5, 2.25*8+10.25) = (11.5, 28.25)
    psq_st(4, 3, 16),         # store (10.25, 1.5) at +16
    psq_l(7, 3, 4, w=1),      # (2.25, 1.0)
    lfs(8, 3, 12),            # f8 = 8.0 -> fctiwz -> 8
    fctiwz(9, 8),
    li(11, 24), stfiwx(9, 3, 11),   # store 8 at +24
    BLR])

data = struct.pack(">4f", 1.5, 2.25, 4.0, 8.0) + b"\0" * 16

HARNESS = r'''
#include "ppc_recomp_shared.h"
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
struct PPCFuncMapping { uint32_t guest; PPCFunc* host; };
extern const PPCFuncMapping PPCFuncMappings[];
PPCFunc* ppcLookupFunc(uint32_t a) { for (auto* m = PPCFuncMappings; m->host; m++) if (m->guest == a) return m->host; return nullptr; }
void ppcUnresolvedCall(PPCContext&, uint32_t a, uint32_t pc) { printf("unresolved %08X from %08X\n", a, pc); exit(3); }
void ppcTrap(PPCContext&, uint8_t*, uint32_t pc) { printf("trap %08X\n", pc); exit(4); }
void ppcSyscall(PPCContext&, uint8_t*, uint32_t) {}
uint64_t ppcReadTimebase() { return 0; }
void ppcPsqLoad(PPCContext&, uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t) { exit(5); }
void ppcPsqStore(PPCContext&, uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t) { exit(5); }
static int fails = 0;
#define CHECK(name, got, want) do { auto g = (got); auto w = (want); if (g != w) { printf("FAIL %-22s got 0x%llX want 0x%llX\n", name, (unsigned long long)g, (unsigned long long)w); fails++; } } while (0)
#define CHECKF(name, got, want) do { double g = (got), w = (want); if (g != w) { printf("FAIL %-22s got %g want %g\n", name, g, w); fails++; } } while (0)
int main() {
    uint8_t* base = (uint8_t*)mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    const uint8_t init[] = { DATA_BYTES };
    memcpy(base + 0x10000000, init, sizeof init);
    PPCContext ctx{};
    ARITH(ctx, base);
    CHECK("addic", ctx.r[4], 0u); CHECK("adde", ctx.r[5], 0xFFFFFFFFu); CHECK("subfic", ctx.r[6], 1u);
    CHECK("rlwinm", ctx.r[7], 0xFFu); CHECK("srawi neg", ctx.r[9], 0xF8000000u); CHECK("srawi -7>>1", ctx.r[11], 0xFFFFFFFCu);
    CHECK("srawi ca", ctx.xer.ca, 1); CHECK("cntlzw", ctx.r[12], 24u);
    ctx = PPCContext{}; LOOP(ctx, base); CHECK("ctr loop", ctx.r[3], 30u); CHECK("ctr end", ctx.ctr, 0u);
    ctx = PPCContext{}; CALL(ctx, base); CHECK("call", ctx.r[3], 31u);
    ctx = PPCContext{}; BRANCH(ctx, base);
    CHECK("blt taken", ctx.r[4], 0xAAu); CHECK("after branch", ctx.r[5], 2u); CHECK("divw", ctx.r[8], (uint32_t)-3); CHECK("mulhwu", ctx.r[10], 0xFFFFFFFEu);
    ctx = PPCContext{}; PS(ctx, base);
    CHECKF("ps_add.ps0", ctx.f[3].ps0, 5.5); CHECKF("ps_add.ps1", ctx.f[3].ps1, 10.25);
    CHECKF("ps_merge10.ps0", ctx.f[4].ps0, 10.25); CHECKF("ps_merge10.ps1", ctx.f[4].ps1, 1.5);
    CHECKF("ps_sum0.ps0", ctx.f[5].ps0, 9.5); CHECKF("ps_sum0.ps1", ctx.f[5].ps1, 10.25);
    CHECKF("ps_madd.ps0", ctx.f[6].ps0, 11.5); CHECKF("ps_madd.ps1", ctx.f[6].ps1, 28.25);
    CHECKF("psq_l w=1 ps0", ctx.f[7].ps0, 2.25); CHECKF("psq_l w=1 ps1", ctx.f[7].ps1, 1.0);
    CHECKF("psq_st lane0", ppcLoadF32(base, 0x10000010), 10.25); CHECKF("psq_st lane1", ppcLoadF32(base, 0x10000014), 1.5);
    CHECK("fctiwz+stfiwx", PPC_LOAD_U32(0x10000018), 8u);
    if (fails) { printf("%d checks failed\n", fails); return 1; }
    printf("ALL CODEGEN CHECKS PASSED\n");
    return 0;
}
'''

def main():
    recomp, inc = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as d:
        rpx = os.path.join(d, "t.rpx")
        open(rpx, "wb").write(build_rpx(words(code), data, func_syms=list(funcs.items())))
        out = os.path.join(d, "ppc")
        r = subprocess.run([recomp, rpx, out], capture_output=True, text=True)
        if r.returncode: print(r.stdout, r.stderr); sys.exit("cafe-recomp failed")
        h = HARNESS.replace("DATA_BYTES", ",".join(str(x) for x in data))
        for n, a in funcs.items(): h = h.replace(n.upper() + "(", f"sub_{a:08X}(")
        open(os.path.join(out, "harness.cpp"), "w").write(h)
        srcs = [os.path.join(out, f) for f in os.listdir(out) if f.endswith(".cpp")]
        exe = os.path.join(d, "t")
        r = subprocess.run(["clang++", "-std=c++17", "-O1", "-Wno-unused-label", "-I", inc, "-I", out, *srcs, "-o", exe],
                           capture_output=True, text=True)
        if r.returncode: print(r.stderr[:4000]); sys.exit("compile failed")
        r = subprocess.run([exe], capture_output=True, text=True)
        print(r.stdout)
        if r.returncode: sys.exit(1)

if __name__ == "__main__":
    main()
