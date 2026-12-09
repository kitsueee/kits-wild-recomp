"""Instruction histogram for a flat big-endian PowerPC (Espresso) code dump.
Usage: python ppcstats.py <code.bin> [base_addr_hex]
Prints every distinct mnemonic with its count, flags unknown encodings."""
import sys
import numpy as np

P = {7:"mulli",8:"subfic",10:"cmpli",11:"cmpi",12:"addic",13:"addic.",14:"addi",15:"addis",16:"bc",17:"sc",18:"b",
     20:"rlwimi",21:"rlwinm",23:"rlwnm",24:"ori",25:"oris",26:"xori",27:"xoris",28:"andi.",29:"andis.",
     32:"lwz",33:"lwzu",34:"lbz",35:"lbzu",36:"stw",37:"stwu",38:"stb",39:"stbu",40:"lhz",41:"lhzu",42:"lha",43:"lhau",
     44:"sth",45:"sthu",46:"lmw",47:"stmw",48:"lfs",49:"lfsu",50:"lfd",51:"lfdu",52:"stfs",53:"stfsu",54:"stfd",55:"stfdu",
     56:"psq_l",57:"psq_lu",60:"psq_st",61:"psq_stu",3:"twi"}
X19 = {0:"mcrf",16:"bclr",33:"crnor",50:"rfi",129:"crandc",150:"isync",193:"crxor",225:"crnand",257:"crand",289:"creqv",417:"crorc",449:"cror",528:"bcctr"}
X31 = {0:"cmp",4:"tw",19:"mfcr",20:"lwarx",23:"lwzx",24:"slw",26:"cntlzw",28:"and",32:"cmpl",54:"dcbst",55:"lwzux",60:"andc",
       83:"mfmsr",86:"dcbf",87:"lbzx",119:"lbzux",124:"nor",144:"mtcrf",146:"mtmsr",150:"stwcx.",151:"stwx",183:"stwux",
       210:"mtsr",215:"stbx",242:"mtsrin",246:"dcbtst",247:"stbux",278:"dcbt",279:"lhzx",284:"eqv",306:"tlbie",310:"eciwx",
       311:"lhzux",316:"xor",339:"mfspr",343:"lhax",371:"mftb",375:"lhaux",407:"sthx",412:"orc",438:"ecowx",439:"sthux",
       444:"or",467:"mtspr",470:"dcbi",476:"nand",512:"mcrxr",533:"lswx",534:"lwbrx",535:"lfsx",536:"srw",566:"tlbsync",
       567:"lfsux",595:"mfsr",597:"lswi",598:"sync",599:"lfdx",631:"lfdux",659:"mfsrin",661:"stswx",662:"stwbrx",663:"stfsx",
       695:"stfsux",725:"stswi",727:"stfdx",759:"stfdux",790:"lhbrx",792:"sraw",824:"srawi",854:"eieio",918:"sthbrx",
       922:"extsh",954:"extsb",982:"icbi",983:"stfiwx",1014:"dcbz"}
X31_XO = {8:"subfc",10:"addc",11:"mulhwu",40:"subf",75:"mulhw",104:"neg",136:"subfe",138:"adde",200:"subfze",202:"addze",
          232:"subfme",234:"addme",235:"mullw",266:"add",459:"divwu",491:"divw"}
X59 = {18:"fdivs",20:"fsubs",21:"fadds",22:"fsqrts",24:"fres",25:"fmuls",28:"fmsubs",29:"fmadds",30:"fnmsubs",31:"fnmadds"}
X63A = {18:"fdiv",20:"fsub",21:"fadd",22:"fsqrt",23:"fsel",25:"fmul",26:"frsqrte",28:"fmsub",29:"fmadd",30:"fnmsub",31:"fnmadd"}
X63 = {0:"fcmpu",12:"frsp",14:"fctiw",15:"fctiwz",32:"fcmpo",38:"mtfsb1",40:"fneg",64:"mcrfs",70:"mtfsb0",72:"fmr",
       134:"mtfsfi",136:"fnabs",264:"fabs",583:"mffs",711:"mtfsf"}
X4_10 = {0:"ps_cmpu0",32:"ps_cmpo0",40:"ps_neg",64:"ps_cmpu1",72:"ps_mr",96:"ps_cmpo1",136:"ps_nabs",264:"ps_abs",
         528:"ps_merge00",560:"ps_merge01",592:"ps_merge10",624:"ps_merge11",1014:"dcbz_l"}
X4_6 = {6:"psq_lx",7:"psq_stx",38:"psq_lux",39:"psq_stux"}
X4_5 = {10:"ps_sum0",11:"ps_sum1",12:"ps_muls0",13:"ps_muls1",14:"ps_madds0",15:"ps_madds1",18:"ps_div",20:"ps_sub",
        21:"ps_add",23:"ps_sel",24:"ps_res",25:"ps_mul",26:"ps_rsqrte",28:"ps_msub",29:"ps_madd",30:"ps_nmsub",31:"ps_nmadd"}

def name(w):
    p = w >> 26
    if p == 19: return X19.get((w >> 1) & 0x3FF)
    if p == 31:
        n = X31.get((w >> 1) & 0x3FF)
        return n or X31_XO.get((w >> 1) & 0x1FF)
    if p == 59: return X59.get((w >> 1) & 0x1F)
    if p == 63: return X63A.get((w >> 1) & 0x1F) or X63.get((w >> 1) & 0x3FF)
    if p == 4:
        return X4_10.get((w >> 1) & 0x3FF) or X4_6.get((w >> 1) & 0x3F) or X4_5.get((w >> 1) & 0x1F)
    return P.get(p)

def main():
    data = np.fromfile(sys.argv[1], dtype=">u4").astype(np.uint32)
    words, counts = np.unique(data, return_counts=True)
    hist, unknown = {}, {}
    for w, c in zip(words.tolist(), counts.tolist()):
        n = name(w)
        if n is None:
            unknown[w] = c
        else:
            hist[n] = hist.get(n, 0) + c
    total = len(data)
    print(f"instructions: {total}, distinct mnemonics: {len(hist)}")
    for n, c in sorted(hist.items(), key=lambda kv: -kv[1]):
        print(f"  {n:12s} {c:9d}  {100*c/total:6.3f}%")
    uk = sum(unknown.values())
    print(f"unknown encodings: {uk} words ({100*uk/total:.3f}%), top:")
    for w, c in sorted(unknown.items(), key=lambda kv: -kv[1])[:15]:
        print(f"  0x{w:08X} x{c}")

if __name__ == "__main__":
    main()
