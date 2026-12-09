"""Build a synthetic RPX (no Nintendo code) and check rpxinfo parses it."""
import struct, subprocess, sys, tempfile, zlib, os

def build_rpx():
    text = b"".join(struct.pack(">I", i) for i in [0x3860002A, 0x4E800020] * 64)  # li r3,42 ; blr
    data = b"hello cafe\0\0"
    fimport = struct.pack(">II", 2, 0) + b"coreinit\0\0\0\0"
    dimport = struct.pack(">II", 1, 0) + b"coreinit\0\0\0\0"
    names = [b"", b".text", b".data", b".fimport_coreinit", b".dimport_coreinit",
             b".symtab", b".strtab", b".rela.text", b".fileinfo", b".shstrtab"]
    shstr = b"\0"; name_off = []
    for n in names:
        if not n: name_off.append(0); continue
        name_off.append(len(shstr)); shstr += n + b"\0"
    strtab = b"\0"; sym_names = {}
    for n in [b"main", b"OSReport", b"OSFatal", b"MEMAllocFromDefaultHeap"]:
        sym_names[n] = len(strtab); strtab += n + b"\0"
    def sym(name, value, info, shndx):
        return struct.pack(">IIIBBH", sym_names[name] if name else 0, value, 0, info, 0, shndx)
    symtab = (sym(None, 0, 0, 0) + sym(b"main", 0x02000000, 0x12, 1)
              + sym(b"OSReport", 0x0200100C, 0x12, 3) + sym(b"OSFatal", 0x02001014, 0x12, 3)
              + sym(b"MEMAllocFromDefaultHeap", 0x10000100, 0x11, 4))
    rela = struct.pack(">IIi", 0x02000004, (2 << 8) | 10, 0) + struct.pack(">IIi", 0x02000008, (4 << 8) | 1, 0)
    fi = bytearray(0x60)
    struct.pack_into(">IIIII", fi, 0, 0xCAFE0402, len(text), 32, len(data), 32)
    struct.pack_into(">II", fi, 0x24, 0x10008000, 0x02008000)
    struct.pack_into(">II", fi, 0x2C, 0x10000, 0)
    struct.pack_into(">II", fi, 0x34, 2, 0x8000)   # flags: RPX, heap
    struct.pack_into(">II", fi, 0x50, 21204, 0)
    fi = bytes(fi)
    def z(b): return struct.pack(">I", len(b)) + zlib.compress(b)
    # (type, flags, addr, payload, link, info, entsize)
    secs = [
        (0, 0, 0, b"", 0, 0, 0),
        (1, 0x08000006, 0x02000000, z(text), 0, 0, 0),
        (1, 0x3, 0x10000000, data, 0, 0, 0),
        (0x80000002, 0x6, 0x02001000, fimport, 0, 0, 0),
        (0x80000002, 0x3, 0x10000100, dimport, 0, 0, 0),
        (2, 0x08000000, 0, z(symtab), 6, 1, 16),
        (3, 0x08000000, 0, z(strtab), 0, 0, 0),
        (4, 0x08000000, 0, z(rela), 5, 1, 12),
        (0x80000004, 0, 0, fi, 0, 0, 0),
        (3, 0, 0, shstr, 0, 0, 0),
    ]
    shoff = 0x40
    body_off = shoff + len(secs) * 0x28
    out_hdrs, body = b"", b""
    for i, (t, fl, addr, payload, link, info, es) in enumerate(secs):
        off = body_off + len(body) if payload else 0
        out_hdrs += struct.pack(">10I", name_off[i], t, fl, addr, off, len(payload), link, info, 4, es)
        body += payload + b"\0" * (-len(payload) % 4)
    ehdr = b"\x7FELF" + bytes([1, 2, 1, 0xCA, 0]) + b"\0" * 7
    ehdr += struct.pack(">HHIIIIIHHHHHH", 0xFE01, 20, 1, 0x02000000, 0, shoff, 0,
                        0x34, 0, 0, 0x28, len(secs), len(secs) - 1)
    ehdr += b"\0" * (shoff - len(ehdr))
    return ehdr + out_hdrs + body

def run(exe, *args):
    r = subprocess.run([exe, *args], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout, r.stderr); sys.exit(f"rpxinfo {' '.join(args)} failed")
    return r.stdout

def main():
    exe = sys.argv[1]
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "synthetic.rpx")
        open(p, "wb").write(build_rpx())
        out = run(exe, p)
        checks = ["Entry point   : 0x02000000", "Imports       : 3", "RPX (executable)",
                  "Code bytes    : 512 (128 instructions)", "coreinit                 2 / 1"]
        secs = run(exe, p, "--sections")
        checks_s = [".text", "zlib", ".fimport_coreinit", "RPL_IMPORTS", "RPL_FILEINFO"]
        imps = run(exe, p, "--imports")
        checks_i = ["OSReport", "OSFatal", "[data] MEMAllocFromDefaultHeap"]
        rel = run(exe, p, "--relocs")
        checks_r = ["R_PPC_REL24", "R_PPC_ADDR32"]
        run(exe, p, "--dump-code", os.path.join(d, "code"))
        dumped = open(os.path.join(d, "code", "02000000_text.bin"), "rb").read()
        bad = [c for c, o in [(c, out) for c in checks] + [(c, secs) for c in checks_s]
               + [(c, imps) for c in checks_i] + [(c, rel) for c in checks_r] if c not in o]
        if len(dumped) != 512 or dumped[:4] != b"\x38\x60\x00\x2A":
            bad.append("dumped code mismatch")
        if bad:
            print(out, secs, imps, rel); sys.exit(f"FAILED: {bad}")
        print(out); print(secs); print("ALL CHECKS PASSED")

if __name__ == "__main__":
    main()
