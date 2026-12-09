"""Sanity checks on cafe-analyse output: cross-function conditional branches and loops split across functions."""
import sys, numpy as np, collections
code, ftxt = sys.argv[1], sys.argv[2]
TS = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x02000020
K=['entry','call','dataptr','codeaddr','gap','manual']
d=np.fromfile(code,dtype='>u4').astype(np.uint32)
F=[(int(l.split()[1],16),int(l.split()[2],16),int(l.split()[3])) for l in open(ftxt) if l[0]=='F']
fn_of=np.full(len(d),-1,dtype=np.int64)
for i,(s,sz,k) in enumerate(F): fn_of[(s-TS)//4:(s+sz-TS)//4]=i
p=d>>26; pcs=TS+4*np.arange(len(d),dtype=np.int64)
bc=np.where((p==16)&((d&1)==0))[0]
bd=(d[bc]&0xFFFC).astype(np.int64); bd=np.where(bd>=0x8000,bd-0x10000,bd); tg=pcs[bc]+bd
cross=fn_of[bc]!=fn_of[(tg-TS)//4]
print('conditional branches:',len(bc),' crossing functions:',int(cross.sum()))
print('  target kinds:',collections.Counter(K[F[fn_of[(t-TS)//4]][2]] for t in tg[cross].tolist()))
# backward unconditional b into a function that precedes the source (likely split loop)
b=np.where((p==18)&((d&1)==0))[0]
li=(d[b]&0x03FFFFFC).astype(np.int64); li=np.where(li>=0x02000000,li-0x04000000,li); bt=pcs[b]+li
ok=(bt>=TS)&(bt<TS+4*len(d))
b,bt=b[ok],bt[ok]
crossb=fn_of[b]!=fn_of[(bt-TS)//4]
mid=np.array([F[fn_of[(t-TS)//4]][0]!=t for t in bt[crossb].tolist()],dtype=bool) if crossb.any() else np.array([])
print('unconditional b crossing functions (tail calls):',int(crossb.sum()),' into the middle of a function:',int(mid.sum()) if len(mid) else 0)
uncovered=int((fn_of<0).sum()); nz=int(((fn_of<0)&(d!=0)).sum())
print('words outside any function:',uncovered,' non-zero:',nz)
