// Minimal Espresso (PowerPC 750CL + paired singles) instruction field helpers.
#pragma once
#include <cstdint>

namespace ppc {

inline uint32_t op(uint32_t w)   { return w >> 26; }
inline uint32_t rD(uint32_t w)   { return (w >> 21) & 31; }
inline uint32_t rS(uint32_t w)   { return (w >> 21) & 31; }
inline uint32_t rA(uint32_t w)   { return (w >> 16) & 31; }
inline uint32_t rB(uint32_t w)   { return (w >> 11) & 31; }
inline uint32_t rC(uint32_t w)   { return (w >> 6) & 31; }
inline uint32_t xo10(uint32_t w) { return (w >> 1) & 0x3FF; }
inline uint32_t xo9(uint32_t w)  { return (w >> 1) & 0x1FF; }
inline uint32_t xo6(uint32_t w)  { return (w >> 1) & 0x3F; }
inline uint32_t xo5(uint32_t w)  { return (w >> 1) & 0x1F; }
inline bool     rc(uint32_t w)   { return w & 1; }
inline bool     lk(uint32_t w)   { return w & 1; }
inline bool     aa(uint32_t w)   { return (w >> 1) & 1; }
inline bool     oe(uint32_t w)   { return (w >> 10) & 1; }
inline int32_t  simm(uint32_t w) { return int16_t(w & 0xFFFF); }
inline uint32_t uimm(uint32_t w) { return w & 0xFFFF; }
inline uint32_t BO(uint32_t w)   { return (w >> 21) & 31; }
inline uint32_t BI(uint32_t w)   { return (w >> 16) & 31; }
inline uint32_t SH(uint32_t w)   { return (w >> 11) & 31; }
inline uint32_t MB(uint32_t w)   { return (w >> 6) & 31; }
inline uint32_t ME(uint32_t w)   { return (w >> 1) & 31; }
inline uint32_t crfD(uint32_t w) { return (w >> 23) & 7; }
inline uint32_t crfS(uint32_t w) { return (w >> 18) & 7; }
inline uint32_t spr(uint32_t w)  { return ((w >> 16) & 31) | (((w >> 11) & 31) << 5); }
// paired-single quantized load/store fields
inline int32_t  psq_d(uint32_t w)  { int32_t d = w & 0xFFF; return d & 0x800 ? d - 0x1000 : d; }
inline uint32_t psq_w(uint32_t w)  { return (w >> 15) & 1; }
inline uint32_t psq_i(uint32_t w)  { return (w >> 12) & 7; }
inline uint32_t psqx_w(uint32_t w) { return (w >> 10) & 1; }
inline uint32_t psqx_i(uint32_t w) { return (w >> 7) & 7; }

// Branch targets
inline uint32_t bTarget(uint32_t w, uint32_t pc) {
    int32_t li = int32_t(w << 6) >> 6 & ~3;
    return aa(w) ? uint32_t(li) : pc + li;
}
inline uint32_t bcTarget(uint32_t w, uint32_t pc) {
    int32_t bd = int16_t(w & 0xFFFC);
    return aa(w) ? uint32_t(bd) : pc + bd;
}
inline bool isB(uint32_t w)      { return op(w) == 18; }
inline bool isBC(uint32_t w)     { return op(w) == 16; }
inline bool isBCLR(uint32_t w)   { return op(w) == 19 && xo10(w) == 16; }
inline bool isBCCTR(uint32_t w)  { return op(w) == 19 && xo10(w) == 528; }
// BO with bit 0x14 set = branch always (ignores CTR and CR)
inline bool boAlways(uint32_t w) { return (BO(w) & 0x14) == 0x14; }

constexpr uint32_t SPR_XER = 1, SPR_LR = 8, SPR_CTR = 9;
constexpr uint32_t SPR_UGQR0 = 896, SPR_GQR0 = 912;

} // namespace ppc
