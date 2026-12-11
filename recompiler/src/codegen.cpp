// Espresso -> C++ code generator.
#include "codegen.h"
#include "ppc_decode.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace recomp {
using namespace ppc;

namespace {

std::string fmt(const char* f, ...) {
    char buf[512];
    va_list ap; va_start(ap, f);
    int n = vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    if (n < int(sizeof buf)) return std::string(buf, n);
    std::string s(size_t(n) + 1, '\0');
    va_start(ap, f); vsnprintf(s.data(), s.size(), f, ap); va_end(ap);
    s.pop_back();
    return s;
}

std::string sanitize(const std::string& s) {
    std::string o;
    for (char ch : s) o += (isalnum((unsigned char)ch) || ch == '_') ? ch : '_';
    return o;
}

struct Program {
    const rpx::Module& m;
    const Analysis& A;
    std::vector<uint8_t> text;          // .text with relocations applied
    uint32_t TS, TE;
    std::unordered_set<uint32_t> funcStarts;
    std::unordered_map<uint32_t, uint32_t> callReloc;      // branch insn -> real target (imports)
    std::unordered_map<uint32_t, std::string> importFunc;  // stub address -> C name
    std::unordered_map<uint32_t, const JumpTable*> tables; // bctr address -> table
    std::unordered_set<uint32_t> spinHints;                // insert ppcSpinHint() before these instructions
    std::unordered_set<uint32_t> entryHooks;               // functions that call ppcEntryHook() on entry
    std::unordered_set<uint32_t> patchedCode;              // instructions replaced by code patches
    uint32_t CB = 0, CE = 0;                               // code cave [CB, CE), translated with the game
    std::vector<uint8_t> cave;
    std::unordered_set<uint32_t> resumePoints;             // game addresses that cave code jumps back into
    std::vector<uint32_t> caveCodePtrs;                     // cave data words that point at game code
    bool inCave(uint32_t a) const { return a >= CB && a < CE; }
    // "lis rX,hi / addi rX,rX,lo / mtctr rX" right before pc: the constant CTR target, or 0
    uint32_t constCtrBefore(uint32_t pc) const {
        if (pc < CB + 12 || !inCave(pc)) return 0;
        uint32_t w1 = word(pc - 12), w2 = word(pc - 8), w3 = word(pc - 4);
        uint32_t r = (w3 >> 21) & 31;
        if (w3 != (0x7C0903A6u | (r << 21))) return 0;                                  // mtctr rX
        if ((w1 >> 26) != 15 || ((w1 >> 21) & 31) != r || ((w1 >> 16) & 31) != 0) return 0; // lis rX, hi
        if ((w2 >> 26) != 14 || ((w2 >> 21) & 31) != r || ((w2 >> 16) & 31) != r) return 0; // addi rX, rX, lo
        return (w1 << 16) + uint32_t(int32_t(int16_t(w2 & 0xFFFF)));
    }

    Program(const rpx::Module& mod, const Analysis& an) : m(mod), A(an) {
        TS = A.textStart; TE = A.textEnd;
        for (auto& s : m.sections) if (s.addr == TS && s.exec()) text = s.data;
        auto symVal = [&](const rpx::Relocation& r) { return m.relocTarget(r); };
        for (auto& r : m.relocations) {
            if (r.offset < TS || r.offset >= TE) continue;
            uint32_t v = symVal(r);
            uint8_t* p = &text[r.offset - TS];
            switch (r.type) {
            case 4: p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); break;                                   // ADDR16_LO
            case 5: p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); break;                           // ADDR16_HI
            case 6: { uint32_t ha = (v + 0x8000) >> 16; p[0] = uint8_t(ha >> 8); p[1] = uint8_t(ha); } break; // ADDR16_HA
            case 10: case 11: callReloc[r.offset & ~3u] = v; break;                                    // REL24/REL14
            default: break;
            }
        }
        for (auto& f : A.functions) funcStarts.insert(f.start);
        for (auto& imp : m.imports)
            if (!imp.isData) importFunc[imp.stubAddr] = "__imp_" + sanitize(imp.library) + "_" + sanitize(imp.name);
        for (auto& t : A.jumpTables) tables[t.bctrAddr] = &t;
        findSpinLoops();
    }
    // BotW's job-queue workers spin-wait on an empty queue. Cemu patches the two loops to give up the time
    // slice; we do the same by calling ppcSpinHint() before the instruction Cemu replaces (pattern - 4).
    // The patterns are matched in the code, so no game-version-specific addresses are hard-coded.
    void findSpinLoops() {
        static const uint32_t loopA[] = {0x80E60000, 0x2C070001, 0x4182FFF8, 0x7D003028, 0x2C080000,
                                         0x4082FFF8, 0x7C00306C, 0x39000001, 0x7D00312D, 0x4082FFE8};
        static const uint32_t loopB[] = {0x800C0000, 0x2C000001, 0x4182FFF8, 0x7CA06028, 0x2C050000,
                                         0x4082FFF8, 0x7C00606C, 0x38800001, 0x7C80612D, 0x4082FFE8};
        for (uint32_t a = TS + 4; a + 40 <= TE; a += 4) {
            bool mA = true, mB = true;
            for (int i = 0; i < 10 && (mA || mB); i++) {
                uint32_t w = word(a + 4 * i);
                mA = mA && w == loopA[i];
                mB = mB && w == loopB[i];
            }
            if (mA || mB) spinHints.insert(a - 4);
        }
    }
    uint32_t word(uint32_t a) const {
        const uint8_t* p = (a >= CB && a < CE) ? &cave[a - CB] : &text[a - TS];
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }
};

class Emitter {
public:
    Emitter(const Program& P, const Function& F, CodegenStats& st) : P(P), F(F), st(st) {}

    std::string run() {
        collectLabels();
        out += fmt("PPC_HOOKABLE_FUNC(sub_%08X) {\n\tuint32_t ea; (void)ea;\n", F.start);
        if (P.entryHooks.count(F.start)) out += fmt("\tif (ppcEntryHook(ctx, base, 0x%08Xu)) return;\n", F.start);
        bool fallsThrough = true;
        for (uint32_t pc = F.start; pc < F.end; pc += 4) {
            if (labels.count(pc)) out += fmt("loc_%08X:\n", pc);
            uint32_t w = P.word(pc);
            if (P.spinHints.count(pc)) { out += "\tppcSpinHint(ctx, base);\n"; st.spinHints++; }
            fallsThrough = !emitInsn(pc, w);
            st.instructions++;
        }
        if (fallsThrough) {
            if (P.funcStarts.count(F.end)) { out += fmt("\tsub_%08X(ctx, base);\n\treturn;\n", F.end); st.fallthroughs++; }
            else out += fmt("\tppcTrap(ctx, base, 0x%08X);\n", F.end);
        }
        out += "}\n\n";
        return std::move(out);
    }

    std::set<uint32_t> callees, imports;

private:
    const Program& P;
    const Function& F;
    CodegenStats& st;
    std::string out;
    std::set<uint32_t> labels;

    bool inFunc(uint32_t a) const { return a >= F.start && a < F.end; }

    void collectLabels() {
        for (uint32_t pc = F.start; pc < F.end; pc += 4) {
            uint32_t w = P.word(pc);
            if (isB(w) && !lk(w) && inFunc(bTarget(w, pc))) labels.insert(bTarget(w, pc));
            if (isBC(w) && !lk(w) && inFunc(bcTarget(w, pc))) labels.insert(bcTarget(w, pc));
            auto t = P.tables.find(pc);
            if (t != P.tables.end()) for (auto x : t->second->targets) if (inFunc(x)) labels.insert(x);
            if (isB(w) && lk(w) && P.inCave(realTarget(pc, w)))
                for (auto x : P.caveCodePtrs) if (inFunc(x) && x != pc + 4) labels.insert(x);
        }
    }
    // after a call into the code cave: continue where the cave code set LR to, if it changed it
    void caveReturn(uint32_t pc) {
        L(fmt("if (ctx.lr != 0x%08X) {", pc + 4));
        for (auto x : P.caveCodePtrs) if (inFunc(x) && x != pc + 4) L(fmt("\tif (ctx.lr == 0x%08X) goto loc_%08X;", x, x));
        L(fmt("\t{ uint32_t t = ctx.lr; PPC_CALL_INDIRECT(t, 0x%08X); return; }", pc));
        L("}");
    }

    // ---- small emit helpers ----
    void L(const std::string& s) { out += '\t'; out += s; out += '\n'; }
    std::string R(uint32_t i) const { return fmt("ctx.r[%u]", i); }
    std::string RA0(uint32_t i) const { return i ? fmt("ctx.r[%u]", i) : std::string("0"); }
    std::string FR(uint32_t i) const { return fmt("ctx.f[%u]", i); }
    void cr0(const std::string& v) { L(fmt("ctx.cr[0].compare<int32_t>((int32_t)(%s), 0, ctx.xer.so);", v.c_str())); }
    void cr0r(uint32_t w, uint32_t d) { if (rc(w)) cr0(R(d)); }
    void unsupported(uint32_t pc, uint32_t w, const char* what) {
        st.unsupported[what]++;
        L(fmt("ppcTrap(ctx, base, 0x%08X); /* unsupported %s %08X */", pc, what, w));
    }

    // Condition for bc-family branches. Emits CTR decrement if needed.
    std::string branchCond(uint32_t w) {
        uint32_t bo = BO(w), bi = BI(w);
        std::string c;
        if (!(bo & 0x04)) {
            L("ctx.ctr--;");
            c = (bo & 0x02) ? "ctx.ctr == 0" : "ctx.ctr != 0";
        }
        if (!(bo & 0x10)) {
            static const char* b[] = {"lt", "gt", "eq", "so"};
            std::string cc = fmt("%sctx.cr[%u].%s", (bo & 0x08) ? "" : "!", bi / 4, b[bi % 4]);
            c = c.empty() ? cc : "(" + c + ") && " + cc;
        }
        return c.empty() ? "true" : c;
    }

    // Emit a direct call to a guest target (function start or import).
    void callTarget(uint32_t pc, uint32_t t) {
        auto imp = P.importFunc.find(t);
        if (imp != P.importFunc.end()) { L(imp->second + "(ctx, base);"); imports.insert(t); st.importCalls++; return; }
        if (P.funcStarts.count(t)) { L(fmt("sub_%08X(ctx, base);", t)); callees.insert(t); return; }
        st.unresolvedBranches++;
        L(fmt("PPC_CALL_INDIRECT(0x%08X, 0x%08X);", t, pc));
    }

    uint32_t realTarget(uint32_t pc, uint32_t w) {
        auto it = P.callReloc.find(pc);
        if (it != P.callReloc.end()) return it->second;
        return isB(w) ? bTarget(w, pc) : bcTarget(w, pc);
    }

    // Returns true if control cannot fall through to the next instruction.
    bool emitInsn(uint32_t pc, uint32_t w) {
        uint32_t o = op(w), d = rD(w), a = rA(w), b = rB(w), c = rC(w);
        switch (o) {
        case 3: { // twi
            uint32_t to = d;
            std::string cond = trapCond(to, R(a), fmt("%d", simm(w)));
            L(fmt("if (%s) ppcTrap(ctx, base, 0x%08X);", cond.c_str(), pc));
            return to == 31;
        }
        case 4: return emitPaired(pc, w);
        case 7: L(fmt("%s = (uint32_t)((int32_t)%s * %d);", R(d).c_str(), R(a).c_str(), simm(w))); return false;
        case 8: L(fmt("ctx.xer.ca = ppcCarryAdd(~%s, (uint32_t)%d, 1);", R(a).c_str(), simm(w)));
                L(fmt("%s = (uint32_t)%d - %s;", R(d).c_str(), simm(w), R(a).c_str())); return false;
        case 10: L(fmt("ctx.cr[%u].compare<uint32_t>(%s, %uu, ctx.xer.so);", crfD(w), R(a).c_str(), uimm(w))); return false;
        case 11: L(fmt("ctx.cr[%u].compare<int32_t>((int32_t)%s, %d, ctx.xer.so);", crfD(w), R(a).c_str(), simm(w))); return false;
        case 12: case 13:
            L(fmt("ctx.xer.ca = ppcCarryAdd(%s, (uint32_t)%d, 0);", R(a).c_str(), simm(w)));
            L(fmt("%s = %s + (uint32_t)%d;", R(d).c_str(), R(a).c_str(), simm(w)));
            if (o == 13) cr0(R(d));
            return false;
        case 14: L(fmt("%s = %s + (uint32_t)%d;", R(d).c_str(), RA0(a).c_str(), simm(w))); return false;
        case 15: L(fmt("%s = %s + 0x%08Xu;", R(d).c_str(), RA0(a).c_str(), uint32_t(simm(w)) << 16)); return false;
        case 16: return emitBC(pc, w);
        case 17: L(fmt("ppcSyscall(ctx, base, 0x%08X);", pc)); return false;
        case 18: return emitB(pc, w);
        case 19: return emitOp19(pc, w);
        case 20: { uint32_t m = ppcMaskC(MB(w), ME(w));
            L(fmt("%s = (ppcRotl(%s, %u) & 0x%08Xu) | (%s & 0x%08Xu);", R(a).c_str(), R(d).c_str(), SH(w), m, R(a).c_str(), ~m));
            if (rc(w)) cr0(R(a)); return false; }
        case 21: { uint32_t m = ppcMaskC(MB(w), ME(w));
            if (SH(w) == 0) L(fmt("%s = %s & 0x%08Xu;", R(a).c_str(), R(d).c_str(), m));
            else L(fmt("%s = ppcRotl(%s, %u) & 0x%08Xu;", R(a).c_str(), R(d).c_str(), SH(w), m));
            if (rc(w)) cr0(R(a)); return false; }
        case 23: { uint32_t m = ppcMaskC(MB(w), ME(w));
            L(fmt("%s = ppcRotl(%s, %s & 31) & 0x%08Xu;", R(a).c_str(), R(d).c_str(), R(b).c_str(), m));
            if (rc(w)) cr0(R(a)); return false; }
        case 24: L(fmt("%s = %s | 0x%Xu;", R(a).c_str(), R(d).c_str(), uimm(w))); return false;
        case 25: L(fmt("%s = %s | 0x%Xu;", R(a).c_str(), R(d).c_str(), uimm(w) << 16)); return false;
        case 26: L(fmt("%s = %s ^ 0x%Xu;", R(a).c_str(), R(d).c_str(), uimm(w))); return false;
        case 27: L(fmt("%s = %s ^ 0x%Xu;", R(a).c_str(), R(d).c_str(), uimm(w) << 16)); return false;
        case 28: L(fmt("%s = %s & 0x%Xu;", R(a).c_str(), R(d).c_str(), uimm(w))); cr0(R(a)); return false;
        case 29: L(fmt("%s = %s & 0x%Xu;", R(a).c_str(), R(d).c_str(), uimm(w) << 16)); cr0(R(a)); return false;
        case 31: return emitOp31(pc, w);
        // D-form integer loads/stores
        case 32: case 33: return ldst(w, "%s = PPC_LOAD_U32(ea);", o == 33);
        case 34: case 35: return ldst(w, "%s = PPC_LOAD_U8(ea);", o == 35);
        case 40: case 41: return ldst(w, "%s = PPC_LOAD_U16(ea);", o == 41);
        case 42: case 43: return ldst(w, "%s = (uint32_t)(int32_t)(int16_t)PPC_LOAD_U16(ea);", o == 43);
        case 36: case 37: return ldst(w, "PPC_STORE_U32(ea, %s);", o == 37);
        case 38: case 39: return ldst(w, "PPC_STORE_U8(ea, %s);", o == 39);
        case 44: case 45: return ldst(w, "PPC_STORE_U16(ea, %s);", o == 45);
        case 46: // lmw
            L(fmt("ea = %s + (uint32_t)%d;", RA0(a).c_str(), simm(w)));
            for (uint32_t r = d; r < 32; r++) L(fmt("ctx.r[%u] = PPC_LOAD_U32(ea + %u);", r, (r - d) * 4));
            return false;
        case 47: // stmw
            L(fmt("ea = %s + (uint32_t)%d;", RA0(a).c_str(), simm(w)));
            for (uint32_t r = d; r < 32; r++) L(fmt("PPC_STORE_U32(ea + %u, ctx.r[%u]);", (r - d) * 4, r));
            return false;
        // floating point loads/stores
        case 48: case 49: return fldst(w, "{ double v = ppcLoadF32(base, ea); %s.ps0 = v; %s.ps1 = v; }", o == 49);
        case 50: case 51: return fldst(w, "%s.ps0 = ppcLoadF64(base, ea);", o == 51);
        case 52: case 53: return fldst(w, "ppcStoreF32(base, ea, %s.ps0);", o == 53);
        case 54: case 55: return fldst(w, "ppcStoreF64(base, ea, %s.ps0);", o == 55);
        case 56: case 57: case 60: case 61: return emitPsq(pc, w);
        case 59: return emitFloat59(pc, w);
        case 63: return emitFloat63(pc, w);
        default: unsupported(pc, w, "primary opcode"); return false;
        }
    }

    static uint32_t ppcMaskC(uint32_t mb, uint32_t me) {
        uint32_t x = 0xFFFFFFFFu >> mb, y = me == 31 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> (me + 1));
        return mb <= me ? (x & y) : (x | y);
    }

    std::string trapCond(uint32_t to, const std::string& x, const std::string& y) {
        if (to == 31) return "true";
        std::vector<std::string> parts;
        if (to & 16) parts.push_back(fmt("(int32_t)%s < (int32_t)%s", x.c_str(), y.c_str()));
        if (to & 8)  parts.push_back(fmt("(int32_t)%s > (int32_t)%s", x.c_str(), y.c_str()));
        if (to & 4)  parts.push_back(fmt("%s == (uint32_t)%s", x.c_str(), y.c_str()));
        if (to & 2)  parts.push_back(fmt("%s < (uint32_t)%s", x.c_str(), y.c_str()));
        if (to & 1)  parts.push_back(fmt("%s > (uint32_t)%s", x.c_str(), y.c_str()));
        if (parts.empty()) return "false";
        std::string s; for (auto& p : parts) s += (s.empty() ? "" : " || ") + p;
        return s;
    }

    bool ldst(uint32_t w, const char* body, bool update) {
        uint32_t d = rD(w), a = rA(w);
        L(fmt("ea = %s + (uint32_t)%d;", (update ? R(a) : RA0(a)).c_str(), simm(w)));
        L(fmt(body, R(d).c_str()));
        if (update) L(fmt("%s = ea;", R(a).c_str()));
        return false;
    }
    bool fldst(uint32_t w, const char* body, bool update) {
        uint32_t d = rD(w), a = rA(w);
        L(fmt("ea = %s + (uint32_t)%d;", (update ? R(a) : RA0(a)).c_str(), simm(w)));
        L(fmt(body, FR(d).c_str(), FR(d).c_str()));
        if (update) L(fmt("%s = ea;", R(a).c_str()));
        return false;
    }
    bool ldstx(uint32_t w, const char* body, bool update, bool isFloat = false) {
        uint32_t d = rD(w), a = rA(w), b = rB(w);
        L(fmt("ea = %s + %s;", (update ? R(a) : RA0(a)).c_str(), R(b).c_str()));
        std::string reg = isFloat ? FR(d) : R(d);
        L(fmt(body, reg.c_str(), reg.c_str()));
        if (update) L(fmt("%s = ea;", R(a).c_str()));
        return false;
    }

    // ---- branches ----
    bool emitB(uint32_t pc, uint32_t w) {
        uint32_t t = realTarget(pc, w);
        if (lk(w)) {
            L(fmt("ctx.lr = 0x%08X;", pc + 4)); callTarget(pc, t);
            if (P.inCave(t) && !P.inCave(pc)) caveReturn(pc);
            // A call written by a code patch may jump into the middle of a function (e.g. the randomizer's
            // "bl" a few instructions ahead): that code returns with the LR it restores from the stack, i.e.
            // to whoever called this function. Do the same: if it didn't come back here, return too.
            else if (P.patchedCode.count(pc) && !P.inCave(t))
                L(fmt("if (ctx.lr != 0x%08X) return;   /* patched call returned past this function */", pc + 4));
            return false;
        }
        if (inFunc(t)) { L(fmt("goto loc_%08X;", t)); return true; }
        st.tailCalls++;
        callTarget(pc, t); L("return;");
        return true;
    }
    bool emitBC(uint32_t pc, uint32_t w) {
        uint32_t t = realTarget(pc, w);
        std::string cond = branchCond(w);
        bool always = cond == "true";
        if (lk(w)) {
            L(fmt("if (%s) {", cond.c_str())); L(fmt("ctx.lr = 0x%08X;", pc + 4)); callTarget(pc, t); L("}");
            return false;
        }
        if (inFunc(t)) L(fmt("if (%s) goto loc_%08X;", cond.c_str(), t));
        else { L(fmt("if (%s) {", cond.c_str())); callTarget(pc, t); L("return;"); L("}"); st.tailCalls++; }
        return always;
    }
    bool emitOp19(uint32_t pc, uint32_t w) {
        uint32_t x = xo10(w);
        static const char* bits[] = {"lt", "gt", "eq", "so"};
        auto crb = [&](uint32_t n) { return fmt("ctx.cr[%u].%s", n / 4, bits[n % 4]); };
        uint32_t bt = rD(w), ba = rA(w), bb = rB(w);
        switch (x) {
        case 0: L(fmt("ctx.cr[%u] = ctx.cr[%u];", crfD(w), crfS(w))); return false; // mcrf
        case 16: { // bclr
            std::string cond = branchCond(w);
            if (lk(w)) {
                L(fmt("if (%s) { uint32_t t = ctx.lr; ctx.lr = 0x%08X; PPC_CALL_INDIRECT(t, 0x%08X); }", cond.c_str(), pc + 4, pc));
                st.indirectCalls++;
                return false;
            }
            if (cond == "true") { L("return;"); return true; }
            L(fmt("if (%s) return;", cond.c_str()));
            return false;
        }
        case 528: { // bcctr
            std::string cond = branchCond(w);
            bool always = cond == "true";
            if (lk(w)) {
                // Cave code "calls" back into the middle of a game function to resume it. That code returns to
                // the game function's own caller (its epilogue reloads LR from the stack), never back here, so
                // translate it as a jump: call it, then leave.
                uint32_t rt = P.constCtrBefore(pc);
                if (rt && P.resumePoints.count(rt) && P.funcStarts.count(rt)) {
                    L(fmt("if (%s) { ctx.lr = 0x%08X; sub_%08X(ctx, base); return; }", cond.c_str(), pc + 4, rt));
                    callees.insert(rt);
                    st.tailCalls++;
                    return always;
                }
                L(fmt("if (%s) { ctx.lr = 0x%08X; PPC_CALL_INDIRECT(ctx.ctr, 0x%08X); }", cond.c_str(), pc + 4, pc));
                st.indirectCalls++;
                return false;
            }
            auto t = P.tables.find(pc);
            if (t != P.tables.end() && always) {
                st.switchTables++;
                const JumpTable& jt = *t->second;
                if (jt.inCode) {
                    L("switch (ctx.ctr) {");
                    for (auto e : jt.targets) if (inFunc(e)) L(fmt("case 0x%08X: goto loc_%08X;", e, e));
                } else {
                    L("switch (ctx.ctr) {");
                    std::set<uint32_t> seen;
                    for (auto e : jt.targets) if (inFunc(e) && seen.insert(e).second) L(fmt("case 0x%08X: goto loc_%08X;", e, e));
                }
                L(fmt("default: PPC_CALL_INDIRECT(ctx.ctr, 0x%08X); return;", pc));
                L("}");
                return true;
            }
            st.indirectCalls++;
            if (always) { L(fmt("PPC_CALL_INDIRECT(ctx.ctr, 0x%08X);", pc)); L("return;"); return true; }
            L(fmt("if (%s) { PPC_CALL_INDIRECT(ctx.ctr, 0x%08X); return; }", cond.c_str(), pc));
            return false;
        }
        case 150: return false; // isync
        case 257: L(fmt("%s = %s & %s;", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        case 449: L(fmt("%s = %s | %s;", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        case 193: L(fmt("%s = %s ^ %s;", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        case 225: L(fmt("%s = !(%s & %s);", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        case 33:  L(fmt("%s = !(%s | %s);", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        case 289: L(fmt("%s = !(%s ^ %s);", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        case 129: L(fmt("%s = %s & !%s;", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        case 417: L(fmt("%s = %s | !%s;", crb(bt).c_str(), crb(ba).c_str(), crb(bb).c_str())); return false;
        default: unsupported(pc, w, "op19"); return false;
        }
    }

    // ---- primary opcode 31 ----
    bool emitOp31(uint32_t pc, uint32_t w) {
        uint32_t d = rD(w), a = rA(w), b = rB(w);
        std::string rd = R(d), ra = R(a), rb = R(b);
        const char* RD = rd.c_str(); const char* RA = ra.c_str(); const char* RB = rb.c_str();
        uint32_t x = xo10(w);
        // XO-form arithmetic (9-bit opcode, OE in bit 10)
        switch (xo9(w)) {
        case 266: L(fmt("%s = %s + %s;", RD, RA, RB)); cr0r(w, d); return false;                          // add
        case 40:  L(fmt("%s = %s - %s;", RD, RB, RA)); cr0r(w, d); return false;                          // subf
        case 104: L(fmt("%s = (uint32_t)0 - %s;", RD, RA)); cr0r(w, d); return false;                      // neg
        case 235: L(fmt("%s = (uint32_t)((int32_t)%s * (int32_t)%s);", RD, RA, RB)); cr0r(w, d); return false; // mullw
        case 75:  L(fmt("%s = (uint32_t)(((int64_t)(int32_t)%s * (int32_t)%s) >> 32);", RD, RA, RB)); cr0r(w, d); return false;
        case 11:  L(fmt("%s = (uint32_t)(((uint64_t)%s * %s) >> 32);", RD, RA, RB)); cr0r(w, d); return false;
        case 491: L(fmt("{ int32_t n = (int32_t)%s, q = (int32_t)%s; %s = (q == 0 || (n == INT32_MIN && q == -1)) ? (n < 0 ? 0xFFFFFFFFu : 0u) : (uint32_t)(n / q); }", RA, RB, RD));
                  cr0r(w, d); return false;                                                                // divw
        case 459: L(fmt("%s = %s ? %s / %s : 0u;", RD, RB, RA, RB)); cr0r(w, d); return false;             // divwu
        case 10:  L(fmt("{ uint32_t s = %s + %s; ctx.xer.ca = s < %s; %s = s; }", RA, RB, RA, RD)); cr0r(w, d); return false; // addc
        case 138: L(fmt("{ uint32_t x = %s, y = %s, ci = ctx.xer.ca; ctx.xer.ca = ppcCarryAdd(x, y, ci); %s = x + y + ci; }", RA, RB, RD)); cr0r(w, d); return false; // adde
        case 8:   L(fmt("{ uint32_t x = %s, y = %s; ctx.xer.ca = ppcCarryAdd(~x, y, 1); %s = y - x; }", RA, RB, RD)); cr0r(w, d); return false; // subfc
        case 136: L(fmt("{ uint32_t x = %s, y = %s, ci = ctx.xer.ca; ctx.xer.ca = ppcCarryAdd(~x, y, ci); %s = ~x + y + ci; }", RA, RB, RD)); cr0r(w, d); return false; // subfe
        case 202: L(fmt("{ uint32_t x = %s, ci = ctx.xer.ca; ctx.xer.ca = ppcCarryAdd(x, 0, ci); %s = x + ci; }", RA, RD)); cr0r(w, d); return false; // addze
        case 200: L(fmt("{ uint32_t x = %s, ci = ctx.xer.ca; ctx.xer.ca = ppcCarryAdd(~x, 0, ci); %s = ~x + ci; }", RA, RD)); cr0r(w, d); return false; // subfze
        case 234: L(fmt("{ uint32_t x = %s, ci = ctx.xer.ca; ctx.xer.ca = ppcCarryAdd(x, 0xFFFFFFFFu, ci); %s = x + ci - 1; }", RA, RD)); cr0r(w, d); return false; // addme
        case 232: L(fmt("{ uint32_t x = %s, ci = ctx.xer.ca; ctx.xer.ca = ppcCarryAdd(~x, 0xFFFFFFFFu, ci); %s = ~x + ci - 1; }", RA, RD)); cr0r(w, d); return false; // subfme
        default: break;
        }
        // X-form: rS is bits 21-25 (named d here), rA is the destination for logical ops
        const char* RS = RD;
        switch (x) {
        case 0:  L(fmt("ctx.cr[%u].compare<int32_t>((int32_t)%s, (int32_t)%s, ctx.xer.so);", crfD(w), RA, RB)); return false;
        case 32: L(fmt("ctx.cr[%u].compare<uint32_t>(%s, %s, ctx.xer.so);", crfD(w), RA, RB)); return false;
        case 4: { std::string cond = trapCond(d, ra, rb); L(fmt("if (%s) ppcTrap(ctx, base, 0x%08X);", cond.c_str(), pc)); return d == 31; }
        case 28:  L(fmt("%s = %s & %s;", RA, RS, RB)); cr0r(w, a); return false;
        case 60:  L(fmt("%s = %s & ~%s;", RA, RS, RB)); cr0r(w, a); return false;
        case 444: L(fmt("%s = %s | %s;", RA, RS, RB)); cr0r(w, a); return false;
        case 412: L(fmt("%s = %s | ~%s;", RA, RS, RB)); cr0r(w, a); return false;
        case 316: L(fmt("%s = %s ^ %s;", RA, RS, RB)); cr0r(w, a); return false;
        case 476: L(fmt("%s = ~(%s & %s);", RA, RS, RB)); cr0r(w, a); return false;
        case 124: L(fmt("%s = ~(%s | %s);", RA, RS, RB)); cr0r(w, a); return false;
        case 284: L(fmt("%s = ~(%s ^ %s);", RA, RS, RB)); cr0r(w, a); return false;
        case 24:  L(fmt("%s = (%s & 0x20) ? 0u : (%s << (%s & 31));", RA, RB, RS, RB)); cr0r(w, a); return false; // slw
        case 536: L(fmt("%s = (%s & 0x20) ? 0u : (%s >> (%s & 31));", RA, RB, RS, RB)); cr0r(w, a); return false; // srw
        case 792: L(fmt("{ uint32_t n = %s & 0x3F; int32_t s = (int32_t)%s; uint32_t r = n > 31 ? (uint32_t)(s >> 31) : (uint32_t)(s >> n); "
                        "ctx.xer.ca = s < 0 && (n > 31 ? true : ((uint32_t)s & ((1u << n) - 1)) != 0); %s = r; }", RB, RS, RA));
                  cr0r(w, a); return false; // sraw
        case 824: { uint32_t sh = b;
                  if (sh == 0) L(fmt("ctx.xer.ca = 0; %s = %s;", RA, RS));
                  else L(fmt("{ int32_t s = (int32_t)%s; ctx.xer.ca = s < 0 && ((uint32_t)s & 0x%Xu) != 0; %s = (uint32_t)(s >> %u); }", RS, (1u << sh) - 1, RA, sh));
                  cr0r(w, a); return false; } // srawi
        case 26:  L(fmt("%s = ppcCntlzw(%s);", RA, RS)); cr0r(w, a); return false;
        case 922: L(fmt("%s = (uint32_t)(int32_t)(int16_t)%s;", RA, RS)); cr0r(w, a); return false;
        case 954: L(fmt("%s = (uint32_t)(int32_t)(int8_t)%s;", RA, RS)); cr0r(w, a); return false;
        // indexed loads/stores
        case 23:  return ldstx(w, "%s = PPC_LOAD_U32(ea);", false);
        case 55:  return ldstx(w, "%s = PPC_LOAD_U32(ea);", true);
        case 87:  return ldstx(w, "%s = PPC_LOAD_U8(ea);", false);
        case 119: return ldstx(w, "%s = PPC_LOAD_U8(ea);", true);
        case 279: return ldstx(w, "%s = PPC_LOAD_U16(ea);", false);
        case 311: return ldstx(w, "%s = PPC_LOAD_U16(ea);", true);
        case 343: return ldstx(w, "%s = (uint32_t)(int32_t)(int16_t)PPC_LOAD_U16(ea);", false);
        case 375: return ldstx(w, "%s = (uint32_t)(int32_t)(int16_t)PPC_LOAD_U16(ea);", true);
        case 534: return ldstx(w, "%s = PPC_BSWAP32(PPC_LOAD_U32(ea));", false);
        case 790: return ldstx(w, "%s = PPC_BSWAP16(PPC_LOAD_U16(ea));", false);
        case 151: return ldstx(w, "PPC_STORE_U32(ea, %s);", false);
        case 183: return ldstx(w, "PPC_STORE_U32(ea, %s);", true);
        case 215: return ldstx(w, "PPC_STORE_U8(ea, %s);", false);
        case 247: return ldstx(w, "PPC_STORE_U8(ea, %s);", true);
        case 407: return ldstx(w, "PPC_STORE_U16(ea, %s);", false);
        case 439: return ldstx(w, "PPC_STORE_U16(ea, %s);", true);
        case 662: return ldstx(w, "PPC_STORE_U32(ea, PPC_BSWAP32(%s));", false);
        case 918: return ldstx(w, "PPC_STORE_U16(ea, PPC_BSWAP16((uint16_t)%s));", false);
        case 535: return ldstx(w, "{ double v = ppcLoadF32(base, ea); %s.ps0 = v; %s.ps1 = v; }", false, true);
        case 567: return ldstx(w, "{ double v = ppcLoadF32(base, ea); %s.ps0 = v; %s.ps1 = v; }", true, true);
        case 599: return ldstx(w, "%s.ps0 = ppcLoadF64(base, ea);", false, true);
        case 631: return ldstx(w, "%s.ps0 = ppcLoadF64(base, ea);", true, true);
        case 663: return ldstx(w, "ppcStoreF32(base, ea, %s.ps0);", false, true);
        case 695: return ldstx(w, "ppcStoreF32(base, ea, %s.ps0);", true, true);
        case 727: return ldstx(w, "ppcStoreF64(base, ea, %s.ps0);", false, true);
        case 759: return ldstx(w, "ppcStoreF64(base, ea, %s.ps0);", true, true);
        case 983: return ldstx(w, "PPC_STORE_U32(ea, (uint32_t)ppcF64Bits(%s.ps0));", false, true); // stfiwx
        case 20: // lwarx
            L(fmt("ea = %s + %s;", RA0(a).c_str(), RB));
            L("ctx.reservedAddr = ea; ctx.reservedVal = *(volatile uint32_t*)PPC_MEM(ea);");
            L(fmt("%s = PPC_BSWAP32(ctx.reservedVal);", RD));
            return false;
        case 150: // stwcx.
            L(fmt("ea = %s + %s;", RA0(a).c_str(), RB));
            L(fmt("ctx.cr[0].lt = ctx.cr[0].gt = 0; ctx.cr[0].so = ctx.xer.so; ctx.cr[0].eq = ctx.reservedAddr == ea && "
                  "__sync_bool_compare_and_swap((volatile uint32_t*)PPC_MEM(ea), ctx.reservedVal, PPC_BSWAP32(%s)); ctx.reservedAddr = 0xFFFFFFFFu;", RS));
            return false;
        case 597: case 725: { // lswi / stswi
            uint32_t nb = b ? b : 32;
            L(fmt("ea = %s;", RA0(a).c_str()));
            uint32_t r = d;
            for (uint32_t i = 0; i < nb; i += 4) {
                uint32_t n = std::min(4u, nb - i);
                if (x == 597) {
                    std::string v;
                    for (uint32_t k = 0; k < n; k++) v += fmt("%s((uint32_t)PPC_LOAD_U8(ea + %u) << %u)", k ? " | " : "", i + k, 24 - 8 * k);
                    L(fmt("ctx.r[%u] = %s;", r, v.c_str()));
                } else {
                    for (uint32_t k = 0; k < n; k++) L(fmt("PPC_STORE_U8(ea + %u, ctx.r[%u] >> %u);", i + k, r, 24 - 8 * k));
                }
                r = (r + 1) & 31;
            }
            return false;
        }
        case 19:  L(fmt("%s = ctx.cr[0].pack() << 28 | ctx.cr[1].pack() << 24 | ctx.cr[2].pack() << 20 | ctx.cr[3].pack() << 16 | "
                        "ctx.cr[4].pack() << 12 | ctx.cr[5].pack() << 8 | ctx.cr[6].pack() << 4 | ctx.cr[7].pack();", RD)); return false; // mfcr
        case 144: { uint32_t crm = (w >> 12) & 0xFF; // mtcrf
            for (int i = 0; i < 8; i++) if (crm & (0x80 >> i)) L(fmt("ctx.cr[%d].unpack(%s >> %d);", i, RS, 28 - 4 * i));
            return false; }
        case 339: return mfspr(pc, w);
        case 467: return mtspr(pc, w);
        case 371: { uint32_t n = spr(w); // mftb
            L(fmt("%s = (uint32_t)(ppcReadTimebase()%s);", RD, n == 269 ? " >> 32" : "")); return false; }
        case 83:  L(fmt("%s = ctx.msr;", RD)); return false;
        case 146: L(fmt("ctx.msr = %s;", RS)); return false;
        case 512: L(fmt("ctx.cr[%u].lt = ctx.xer.so; ctx.cr[%u].gt = ctx.xer.ov; ctx.cr[%u].eq = ctx.xer.ca; ctx.cr[%u].so = 0; ctx.xer.so = ctx.xer.ov = ctx.xer.ca = 0;",
                        crfD(w), crfD(w), crfD(w), crfD(w))); return false; // mcrxr
        case 1014: L(fmt("ea = (%s + %s) & ~31u; memset(PPC_MEM(ea), 0, 32);", RA0(a).c_str(), RB)); return false; // dcbz
        case 54: case 86: case 246: case 278: case 470: case 982: case 598: case 854: return false; // cache/sync no-ops
        default: unsupported(pc, w, "op31"); return false;
        }
    }

    bool mfspr(uint32_t pc, uint32_t w) {
        uint32_t n = spr(w);
        std::string rd = R(rD(w));
        if (n == SPR_LR) L(rd + " = ctx.lr;");
        else if (n == SPR_CTR) L(rd + " = ctx.ctr;");
        else if (n == SPR_XER) L(rd + " = (uint32_t)ctx.xer.so << 31 | (uint32_t)ctx.xer.ov << 30 | (uint32_t)ctx.xer.ca << 29 | ctx.xer.count;");
        else if (n >= SPR_UGQR0 && n < SPR_UGQR0 + 8) L(fmt("%s = ctx.gqr[%u];", rd.c_str(), n - SPR_UGQR0));
        else if (n >= SPR_GQR0 && n < SPR_GQR0 + 8) L(fmt("%s = ctx.gqr[%u];", rd.c_str(), n - SPR_GQR0));
        else unsupported(pc, w, "mfspr");
        return false;
    }
    bool mtspr(uint32_t pc, uint32_t w) {
        uint32_t n = spr(w);
        std::string rs = R(rS(w));
        if (n == SPR_LR) L("ctx.lr = " + rs + ";");
        else if (n == SPR_CTR) L("ctx.ctr = " + rs + ";");
        else if (n == SPR_XER) L(fmt("ctx.xer.so = %s >> 31; ctx.xer.ov = (%s >> 30) & 1; ctx.xer.ca = (%s >> 29) & 1; ctx.xer.count = %s & 0x7F;",
                                     rs.c_str(), rs.c_str(), rs.c_str(), rs.c_str()));
        else if (n >= SPR_UGQR0 && n < SPR_UGQR0 + 8) L(fmt("ctx.gqr[%u] = %s;", n - SPR_UGQR0, rs.c_str()));
        else if (n >= SPR_GQR0 && n < SPR_GQR0 + 8) L(fmt("ctx.gqr[%u] = %s;", n - SPR_GQR0, rs.c_str()));
        else unsupported(pc, w, "mtspr");
        return false;
    }

    // ---- floating point ----
    bool emitFloat59(uint32_t pc, uint32_t w) { // single precision, result also written to ps1
        uint32_t d = rD(w), a = rA(w), b = rB(w), c = rC(w);
        auto A = FR(a) + ".ps0", B = FR(b) + ".ps0", C = FR(c) + ".ps0";
        std::string e;
        switch (xo5(w)) {
        case 18: e = A + " / " + B; break;
        case 20: e = A + " - " + B; break;
        case 21: e = A + " + " + B; break;
        case 22: e = "std::sqrt(" + B + ")"; break;
        case 24: e = "1.0 / " + B; break;
        case 25: e = A + " * " + C; break;
        case 28: e = "std::fma(" + A + ", " + C + ", -" + B + ")"; break;
        case 29: e = "std::fma(" + A + ", " + C + ", " + B + ")"; break;
        case 30: e = "-std::fma(" + A + ", " + C + ", -" + B + ")"; break;
        case 31: e = "-std::fma(" + A + ", " + C + ", " + B + ")"; break;
        default: unsupported(pc, w, "op59"); return false;
        }
        L(fmt("{ double r = ppcRoundSingle(%s); %s.ps0 = r; %s.ps1 = r; }", e.c_str(), FR(d).c_str(), FR(d).c_str()));
        if (rc(w)) L("ctx.cr[1].unpack(ctx.fpscr >> 28);");
        return false;
    }
    bool emitFloat63(uint32_t pc, uint32_t w) {
        uint32_t d = rD(w), a = rA(w), b = rB(w), c = rC(w);
        auto A = FR(a) + ".ps0", B = FR(b) + ".ps0", C = FR(c) + ".ps0", D = FR(d) + ".ps0";
        std::string e;
        switch (xo5(w)) {
        case 18: e = A + " / " + B; break;
        case 20: e = A + " - " + B; break;
        case 21: e = A + " + " + B; break;
        case 22: e = "std::sqrt(" + B + ")"; break;
        case 23: e = "(" + A + " >= 0.0) ? " + C + " : " + B; break;
        case 25: e = A + " * " + C; break;
        case 26: e = "ppcFrsqrte(" + B + ")"; break;
        case 28: e = "std::fma(" + A + ", " + C + ", -" + B + ")"; break;
        case 29: e = "std::fma(" + A + ", " + C + ", " + B + ")"; break;
        case 30: e = "-std::fma(" + A + ", " + C + ", -" + B + ")"; break;
        case 31: e = "-std::fma(" + A + ", " + C + ", " + B + ")"; break;
        default: break;
        }
        if (!e.empty()) {
            L(fmt("%s = %s;", D.c_str(), e.c_str()));
            if (rc(w)) L("ctx.cr[1].unpack(ctx.fpscr >> 28);");
            return false;
        }
        switch (xo10(w)) {
        case 0: case 32: L(fmt("ctx.cr[%u].compareF(%s, %s);", crfD(w), A.c_str(), B.c_str())); return false; // fcmpu/fcmpo
        case 12: L(fmt("{ double r = ppcRoundSingle(%s); %s.ps0 = r; %s.ps1 = r; }", B.c_str(), FR(d).c_str(), FR(d).c_str())); break; // frsp
        case 14: L(fmt("%s = ppcBitsF64(0xFFF8000000000000ull | (uint32_t)ppcFctiw(%s));", D.c_str(), B.c_str())); break;
        case 15: L(fmt("%s = ppcBitsF64(0xFFF8000000000000ull | (uint32_t)ppcFctiwz(%s));", D.c_str(), B.c_str())); break;
        case 40: L(fmt("%s = -%s;", D.c_str(), B.c_str())); break;
        case 72: L(fmt("%s = %s;", D.c_str(), B.c_str())); break;
        case 136: L(fmt("%s = -std::fabs(%s);", D.c_str(), B.c_str())); break;
        case 264: L(fmt("%s = std::fabs(%s);", D.c_str(), B.c_str())); break;
        case 583: L(fmt("%s = ppcBitsF64(ctx.fpscr);", D.c_str())); break;                          // mffs
        case 711: { uint32_t fm = (w >> 17) & 0xFF; uint32_t mask = 0;                                 // mtfsf
            for (int i = 0; i < 8; i++) if (fm & (0x80 >> i)) mask |= 0xFu << (28 - 4 * i);
            L(fmt("ctx.fpscr = (ctx.fpscr & ~0x%08Xu) | ((uint32_t)ppcF64Bits(%s) & 0x%08Xu);", mask, B.c_str(), mask)); break; }
        case 38: L(fmt("ctx.fpscr |= 0x%08Xu;", 0x80000000u >> d)); break;                             // mtfsb1
        case 70: L(fmt("ctx.fpscr &= ~0x%08Xu;", 0x80000000u >> d)); break;                            // mtfsb0
        case 134: { uint32_t sh = 28 - 4 * crfD(w), imm = (w >> 12) & 0xF;                              // mtfsfi
            L(fmt("ctx.fpscr = (ctx.fpscr & ~0x%08Xu) | 0x%08Xu;", 0xFu << sh, imm << sh)); break; }
        case 64: L(fmt("ctx.cr[%u].unpack(ctx.fpscr >> %u);", crfD(w), 28 - 4 * crfS(w))); return false; // mcrfs
        default: unsupported(pc, w, "op63"); return false;
        }
        if (rc(w)) L("ctx.cr[1].unpack(ctx.fpscr >> 28);");
        return false;
    }

    // ---- paired singles ----
    bool emitPsq(uint32_t pc, uint32_t w) {
        uint32_t o = op(w), d = rD(w), a = rA(w);
        bool load = o == 56 || o == 57, update = o == 57 || o == 61;
        uint32_t W = psq_w(w), I = psq_i(w);
        L(fmt("ea = %s + (uint32_t)%d;", (update ? R(a) : RA0(a)).c_str(), psq_d(w)));
        psqBody(load, d, W, I);
        if (update) L(fmt("%s = ea;", R(a).c_str()));
        return false;
    }
    void psqBody(bool load, uint32_t d, uint32_t W, uint32_t I) {
        std::string f = FR(d);
        if (I == 0) { // GQR0 is always "float, no scaling" on Cafe OS
            if (load) {
                if (W) L(fmt("%s.ps0 = ppcLoadF32(base, ea); %s.ps1 = 1.0;", f.c_str(), f.c_str()));
                else L(fmt("%s.ps0 = ppcLoadF32(base, ea); %s.ps1 = ppcLoadF32(base, ea + 4);", f.c_str(), f.c_str()));
            } else {
                L(fmt("ppcStoreF32(base, ea, %s.ps0);", f.c_str()));
                if (!W) L(fmt("ppcStoreF32(base, ea + 4, %s.ps1);", f.c_str()));
            }
        } else if (load) L(fmt("ppcPsqLoad(ctx, base, ea, %u, %u, %u);", d, W, I));
        else L(fmt("ppcPsqStore(ctx, base, ea, %u, %u, %u);", d, W, I));
    }

    bool emitPaired(uint32_t pc, uint32_t w) {
        uint32_t d = rD(w), a = rA(w), b = rB(w), c = rC(w);
        std::string D = FR(d), A = FR(a), B = FR(b), C = FR(c);
        auto two = [&](const std::string& e0, const std::string& e1) {
            L(fmt("{ double r0 = ppcRoundSingle(%s), r1 = ppcRoundSingle(%s); %s.ps0 = r0; %s.ps1 = r1; }",
                  e0.c_str(), e1.c_str(), D.c_str(), D.c_str()));
        };
        auto raw2 = [&](const std::string& e0, const std::string& e1) {
            L(fmt("{ double r0 = %s, r1 = %s; %s.ps0 = r0; %s.ps1 = r1; }", e0.c_str(), e1.c_str(), D.c_str(), D.c_str()));
        };
        auto lane = [](const std::string& r, int i) { return r + (i ? ".ps1" : ".ps0"); };
        switch (xo10(w)) {
        case 0: case 32: L(fmt("ctx.cr[%u].compareF(%s.ps0, %s.ps0);", crfD(w), A.c_str(), B.c_str())); return false;
        case 64: case 96: L(fmt("ctx.cr[%u].compareF(%s.ps1, %s.ps1);", crfD(w), A.c_str(), B.c_str())); return false;
        case 40:  raw2("-" + lane(B, 0), "-" + lane(B, 1)); return false;
        case 72:  raw2(lane(B, 0), lane(B, 1)); return false;
        case 136: raw2("-std::fabs(" + lane(B, 0) + ")", "-std::fabs(" + lane(B, 1) + ")"); return false;
        case 264: raw2("std::fabs(" + lane(B, 0) + ")", "std::fabs(" + lane(B, 1) + ")"); return false;
        case 528: raw2(lane(A, 0), lane(B, 0)); return false;
        case 560: raw2(lane(A, 0), lane(B, 1)); return false;
        case 592: raw2(lane(A, 1), lane(B, 0)); return false;
        case 624: raw2(lane(A, 1), lane(B, 1)); return false;
        case 1014: L(fmt("ea = (%s + %s) & ~31u; memset(PPC_MEM(ea), 0, 32);", RA0(a).c_str(), R(b).c_str())); return false; // dcbz_l
        default: break;
        }
        switch (xo6(w)) {
        case 6: case 7: case 38: case 39: {
            bool load = !(xo6(w) & 1), update = xo6(w) >= 38;
            L(fmt("ea = %s + %s;", (update ? R(a) : RA0(a)).c_str(), R(b).c_str()));
            psqBody(load, d, psqx_w(w), psqx_i(w));
            if (update) L(fmt("%s = ea;", R(a).c_str()));
            return false;
        }
        default: break;
        }
        auto fma2 = [&](int ci0, int ci1, const char* sgnB, bool neg) {
            std::string e0 = fmt("std::fma(%s, %s, %s%s)", lane(A, 0).c_str(), lane(C, ci0).c_str(), sgnB, lane(B, 0).c_str());
            std::string e1 = fmt("std::fma(%s, %s, %s%s)", lane(A, 1).c_str(), lane(C, ci1).c_str(), sgnB, lane(B, 1).c_str());
            if (neg) { e0 = "-" + e0; e1 = "-" + e1; }
            two(e0, e1);
        };
        switch (xo5(w)) {
        case 10: L(fmt("{ double r0 = ppcRoundSingle(%s + %s), r1 = %s; %s.ps0 = r0; %s.ps1 = r1; }",
                       lane(A, 0).c_str(), lane(B, 1).c_str(), lane(C, 1).c_str(), D.c_str(), D.c_str())); return false; // ps_sum0
        case 11: L(fmt("{ double r0 = %s, r1 = ppcRoundSingle(%s + %s); %s.ps0 = r0; %s.ps1 = r1; }",
                       lane(C, 0).c_str(), lane(A, 0).c_str(), lane(B, 1).c_str(), D.c_str(), D.c_str())); return false; // ps_sum1
        case 12: two(lane(A, 0) + " * " + lane(C, 0), lane(A, 1) + " * " + lane(C, 0)); return false;          // ps_muls0
        case 13: two(lane(A, 0) + " * " + lane(C, 1), lane(A, 1) + " * " + lane(C, 1)); return false;          // ps_muls1
        case 14: fma2(0, 0, "", false); return false;                                                       // ps_madds0
        case 15: fma2(1, 1, "", false); return false;                                                       // ps_madds1
        case 18: two(lane(A, 0) + " / " + lane(B, 0), lane(A, 1) + " / " + lane(B, 1)); return false;
        case 20: two(lane(A, 0) + " - " + lane(B, 0), lane(A, 1) + " - " + lane(B, 1)); return false;
        case 21: two(lane(A, 0) + " + " + lane(B, 0), lane(A, 1) + " + " + lane(B, 1)); return false;
        case 23: raw2("(" + lane(A, 0) + " >= 0.0) ? " + lane(C, 0) + " : " + lane(B, 0),
                      "(" + lane(A, 1) + " >= 0.0) ? " + lane(C, 1) + " : " + lane(B, 1)); return false; // ps_sel
        case 24: two("1.0 / " + lane(B, 0), "1.0 / " + lane(B, 1)); return false;                               // ps_res
        case 25: two(lane(A, 0) + " * " + lane(C, 0), lane(A, 1) + " * " + lane(C, 1)); return false;
        case 26: two("ppcFrsqrte(" + lane(B, 0) + ")", "ppcFrsqrte(" + lane(B, 1) + ")"); return false;
        case 28: fma2(0, 1, "-", false); return false;  // ps_msub
        case 29: fma2(0, 1, "", false); return false;   // ps_madd
        case 30: fma2(0, 1, "-", true); return false;   // ps_nmsub
        case 31: fma2(0, 1, "", true); return false;    // ps_nmadd
        default: unsupported(pc, w, "op4"); return false;
        }
    }
};

// Only rewrite files whose content changed, so re-running cafe-recomp doesn't force a full rebuild.
void writeFile(const std::filesystem::path& p, const std::string& s) {
    {
        std::ifstream in(p, std::ios::binary);
        if (in) {
            std::string old((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (old == s) return;
        }
    }
    std::ofstream(p, std::ios::binary).write(s.data(), s.size());
}

} // namespace

CodegenStats generate(const rpx::Module& m, const Analysis& A, const CodegenOptions& opt) {
    namespace fs = std::filesystem;
    Program P(m, A);
    P.entryHooks = opt.entryHooks;
    P.patchedCode = opt.patchedCode;
    if (!opt.caveBytes.empty()) {
        P.CB = opt.caveBase;
        P.CE = opt.caveBase + (uint32_t)opt.caveBytes.size();
        P.cave = opt.caveBytes;
        for (auto& f : opt.caveFunctions) P.funcStarts.insert(f.start);
        P.resumePoints.insert(opt.resumePoints.begin(), opt.resumePoints.end());
        // cave code can "return" to a different game address by loading LR from a pointer (FPS++ skips the
        // game's vsync wait this way), so every game address stored in the cave is a possible return point
        for (uint32_t a = P.CB; a + 4 <= P.CE; a += 4) {
            uint32_t v = P.word(a);
            if (v >= P.TS && v < P.TE && !(v & 3)) P.caveCodePtrs.push_back(v);
        }
    }
    // imports used by patches: reuse the game's own import entry when it imports the same function
    struct FuncImport { std::string library, name; uint32_t stub; };
    std::vector<FuncImport> extraImports;
    for (auto& pi : opt.patchImports) {
        std::string cname = "__imp_" + sanitize(pi.library) + "_" + sanitize(pi.name);
        bool known = false;
        for (auto& [addr, n] : P.importFunc) if (n == cname) { known = true; break; }
        P.importFunc[pi.address] = cname;
        if (!known) extraImports.push_back({pi.library, pi.name, pi.address});
    }
    std::vector<Function> allFunctions = A.functions;
    allFunctions.insert(allFunctions.end(), opt.caveFunctions.begin(), opt.caveFunctions.end());
    CodegenStats st;
    fs::create_directories(opt.outDir);
    // old ppc_recomp.N.cpp files from an earlier run with more files would otherwise be built too
    for (auto& e : fs::directory_iterator(opt.outDir)) {
        auto n = e.path().filename().string();
        if (n.rfind("ppc_recomp.", 0) == 0 && e.path().extension() == ".cpp") fs::remove(e.path());
    }
    std::set<uint32_t> usedImports;

    const char* header = "// Generated by cafe-recomp. Do not edit.\n#include \"ppc_recomp_shared.h\"\n\n";
    std::string cur = header;
    size_t curInsns = 0;
    auto flush = [&]() {
        writeFile(fs::path(opt.outDir) / fmt("ppc_recomp.%zu.cpp", st.files), cur);
        st.files++; cur = header; curInsns = 0;
    };
    for (auto& f : allFunctions) {
        Emitter e(P, f, st);
        cur += e.run();
        usedImports.insert(e.imports.begin(), e.imports.end());
        st.functions++;
        curInsns += f.size() / 4;
        if (curInsns >= opt.instructionsPerFile) flush();
    }
    if (curInsns) flush();

    // shared header: declarations of every function and every import
    std::string sh = "// Generated by cafe-recomp. Do not edit.\n#pragma once\n#include \"ppc_context.h\"\n\n";
    sh += fmt("#define PPC_TEXT_START 0x%08Xu\n#define PPC_TEXT_END 0x%08Xu\n#define PPC_ENTRY_POINT 0x%08Xu\n\n", A.textStart, A.textEnd, m.entry);
    for (auto& f : allFunctions) sh += fmt("PPC_EXTERN_FUNC(sub_%08X);\n", f.start);
    sh += "\n// Cafe OS library imports, implemented by the runtime\n";
    std::set<std::string> impNames;
    for (auto& [addr, name] : P.importFunc) impNames.insert(name);
    for (auto& n : impNames) sh += "PPC_EXTERN_FUNC(" + n + ");\n";
    writeFile(fs::path(opt.outDir) / "ppc_recomp_shared.h", sh);

    // address -> function table for indirect calls
    std::string mp = "// Generated by cafe-recomp. Do not edit.\n#include \"ppc_recomp_shared.h\"\n\n"
                     "struct PPCFuncMapping { uint32_t guest; PPCFunc* host; };\n"
                     "extern const PPCFuncMapping PPCFuncMappings[] = {\n";
    for (auto& f : allFunctions) mp += fmt("\t{ 0x%08X, sub_%08X },\n", f.start, f.start);
    mp += "\t{ 0, nullptr }\n};\n\n// import stub address -> implementation (used for data-import function pointers)\n"
          "extern const PPCFuncMapping PPCImportMappings[] = {\n";
    std::vector<std::pair<uint32_t, std::string>> imps(P.importFunc.begin(), P.importFunc.end());
    std::sort(imps.begin(), imps.end());
    for (auto& [addr, name] : imps) mp += fmt("\t{ 0x%08X, %s },\n", addr, name.c_str());
    mp += "\t{ 0, nullptr }\n};\n";
    writeFile(fs::path(opt.outDir) / "ppc_func_mapping.cpp", mp);

    // import entry points: each forwards to the runtime's HLE dispatcher by id
    {
        std::string ic = "// Generated by cafe-recomp. Do not edit.\n#include \"ppc_recomp_shared.h\"\n\n"
                         "extern const PPCImportInfo PPCFuncImports[] = {\n";
        std::vector<FuncImport> fimps;
        for (auto& imp : m.imports) if (!imp.isData) fimps.push_back({imp.library, imp.name, imp.stubAddr});
        std::sort(fimps.begin(), fimps.end(), [](auto& x, auto& y) { return x.stub < y.stub; });
        fimps.insert(fimps.end(), extraImports.begin(), extraImports.end());   // imports only patches use
        for (auto& i : fimps) ic += fmt("\t{ \"%s\", \"%s\", 0x%08X },\n", i.library.c_str(), i.name.c_str(), i.stub);
        ic += "\t{ nullptr, nullptr, 0 }\n};\n\nextern const PPCImportInfo PPCDataImports[] = {\n";
        for (auto& [stub, slot] : m.dataImportSlot)
            for (auto& i : m.imports) if (i.isData && i.stubAddr == stub)
                ic += fmt("\t{ \"%s\", \"%s\", 0x%08X },\n", i.library.c_str(), i.name.c_str(), slot);
        ic += "\t{ nullptr, nullptr, 0 }\n};\n\n";
        for (size_t k = 0; k < fimps.size(); k++)
            ic += fmt("PPC_FUNC(__imp_%s_%s) { ppcHleCall(ctx, base, %zu); }\n", sanitize(fimps[k].library).c_str(), sanitize(fimps[k].name).c_str(), k);
        writeFile(fs::path(opt.outDir) / "ppc_imports.cpp", ic);
    }

    // code patches: bytes the runtime writes into guest memory at startup (data edits and the code cave image)
    {
        std::string pc = "// Generated by cafe-recomp. Do not edit.\n#include \"ppc_recomp_shared.h\"\n\n";
        for (size_t k = 0; k < opt.memoryWrites.size(); k++) {
            auto& w = opt.memoryWrites[k];
            pc += fmt("static const uint8_t patchBytes%zu[] = {", k);
            for (size_t b = 0; b < w.bytes.size(); b++) pc += fmt("%s0x%02X", b == 0 ? "\n\t" : b % 24 ? "," : ",\n\t", w.bytes[b]);
            pc += "\n};\n";
        }
        pc += "extern const PPCMemoryPatch PPCMemoryPatches[] = {\n";
        for (size_t k = 0; k < opt.memoryWrites.size(); k++)
            pc += fmt("\t{ 0x%08X, %zu, patchBytes%zu },\n", opt.memoryWrites[k].address, opt.memoryWrites[k].bytes.size(), k);
        pc += "\t{ 0, 0, nullptr }\n};\n";
        pc += "extern const char* const PPCPatchPacks[] = {";
        for (auto& n : opt.patchPacks) pc += " \"" + n + "\",";
        pc += " nullptr };\n";
        writeFile(fs::path(opt.outDir) / "ppc_patches.cpp", pc);
    }

    // list of imports, so the runtime knows what it must implement
    std::string il;
    for (auto& [addr, name] : imps) il += fmt("%08X %s%s\n", addr, name.c_str(), usedImports.count(addr) ? "" : " (unused)");
    writeFile(fs::path(opt.outDir) / "imports.txt", il);
    return st;
}

} // namespace recomp
