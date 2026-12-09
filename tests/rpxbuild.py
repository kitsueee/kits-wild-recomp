"""Tiny RPX writer and PowerPC assembler helpers for tests (no Nintendo data)."""
import struct, zlib

def build_rpx(text, data=b"", text_addr=0x02000000, data_addr=0x10000000, entry=None, func_syms=()):
    """func_syms: list of (name, addr) placed in .symtab as STT_FUNC."""
    names = [b"", b".text", b".data", b".symtab", b".strtab", b".fileinfo", b".shstrtab"]
    shstr, name_off = b"\0", []
    for n in names:
        if not n: name_off.append(0); continue
        name_off.append(len(shstr)); shstr += n + b"\0"
    strtab, symtab = b"\0", struct.pack(">IIIBBH", 0, 0, 0, 0, 0, 0)
    for name, addr in func_syms:
        off = len(strtab); strtab += name.encode() + b"\0"
        symtab += struct.pack(">IIIBBH", off, addr, 0, 0x12, 0, 1)
    fi = bytearray(0x60)
    struct.pack_into(">IIIII", fi, 0, 0xCAFE0402, len(text), 32, len(data), 32)
    struct.pack_into(">I", fi, 0x34, 2)
    z = lambda b: struct.pack(">I", len(b)) + zlib.compress(b)
    secs = [
        (0, 0, 0, b"", 0, 0, 0),
        (1, 0x08000006, text_addr, z(text), 0, 0, 0),
        (1, 0x3, data_addr, data, 0, 0, 0),
        (2, 0x08000000, 0, z(symtab), 4, 1, 16),
        (3, 0x08000000, 0, z(strtab), 0, 0, 0),
        (0x80000004, 0, 0, bytes(fi), 0, 0, 0),
        (3, 0, 0, shstr, 0, 0, 0),
    ]
    shoff = 0x40
    body_off = shoff + len(secs) * 0x28
    hdrs, body = b"", b""
    for i, (t, fl, addr, payload, link, info, es) in enumerate(secs):
        off = body_off + len(body) if payload else 0
        hdrs += struct.pack(">10I", name_off[i], t, fl, addr, off, len(payload), link, info, 4, es)
        body += payload + b"\0" * (-len(payload) % 4)
    e = b"\x7FELF" + bytes([1, 2, 1, 0xCA, 0]) + b"\0" * 7
    e += struct.pack(">HHIIIIIHHHHHH", 0xFE01, 20, 1, entry if entry is not None else text_addr, 0, shoff, 0,
                     0x34, 0, 0, 0x28, len(secs), len(secs) - 1)
    e += b"\0" * (shoff - len(e))
    return e + hdrs + body

# ---- assembler helpers (return 32-bit words) ----
def D(op, d, a, imm): return (op << 26) | (d << 21) | (a << 16) | (imm & 0xFFFF)
def X(d, a, b, xo, rc=0, op=31): return (op << 26) | (d << 21) | (a << 16) | (b << 11) | (xo << 1) | rc
def addi(d, a, i): return D(14, d, a, i)
def li(d, i): return addi(d, 0, i)
def addis(d, a, i): return D(15, d, a, i)
def addic(d, a, i): return D(12, d, a, i)
def subfic(d, a, i): return D(8, d, a, i)
def ori(a, s, i): return D(24, s, a, i)
def lwz(d, a, off): return D(32, d, a, off)
def stw(s, a, off): return D(36, s, a, off)
def lfs(d, a, off): return D(48, d, a, off)
def cmpwi(crf, a, i): return (11 << 26) | (crf << 23) | (a << 16) | (i & 0xFFFF)
def rlwinm(a, s, sh, mb, me, rc=0): return (21 << 26) | (s << 21) | (a << 16) | (sh << 11) | (mb << 6) | (me << 1) | rc
def adde(d, a, b): return X(d, a, b, 138)
def subfc(d, a, b): return X(d, a, b, 8)
def divw(d, a, b): return X(d, a, b, 491)
def mulhwu(d, a, b): return X(d, a, b, 11)
def srawi(a, s, sh): return X(s, a, sh, 824)
def cntlzw(a, s): return X(s, a, 0, 26)
def mtspr(n, s): return (31 << 26) | (s << 21) | ((n & 31) << 16) | ((n >> 5) << 11) | (467 << 1)
def mtctr(s): return mtspr(9, s)
def bc(bo, bi, disp): return (16 << 26) | (bo << 21) | (bi << 16) | (disp & 0xFFFC)
def bdnz(disp): return bc(16, 0, disp)
def blt(disp, crf=0): return bc(12, crf * 4 + 0, disp)
def b(disp, link=0): return (18 << 26) | (disp & 0x03FFFFFC) | link
def bl(disp): return b(disp, 1)
BLR = 0x4E800020
def psq_l(d, a, off, w=0, i=0): return (56 << 26) | (d << 21) | (a << 16) | (w << 15) | (i << 12) | (off & 0xFFF)
def psq_st(s, a, off, w=0, i=0): return (60 << 26) | (s << 21) | (a << 16) | (w << 15) | (i << 12) | (off & 0xFFF)
def ps_add(d, a, b_): return (4 << 26) | (d << 21) | (a << 16) | (b_ << 11) | (21 << 1)
def ps_merge10(d, a, b_): return (4 << 26) | (d << 21) | (a << 16) | (b_ << 11) | (592 << 1)
def ps_sum0(d, a, b_, c): return (4 << 26) | (d << 21) | (a << 16) | (b_ << 11) | (c << 6) | (10 << 1)
def ps_madd(d, a, c, b_): return (4 << 26) | (d << 21) | (a << 16) | (b_ << 11) | (c << 6) | (29 << 1)
def fctiwz(d, b_): return X(d, 0, b_, 15, op=63)
def stfiwx(s, a, b_): return X(s, a, b_, 983)

def words(ws): return b"".join(struct.pack(">I", w & 0xFFFFFFFF) for w in ws)
