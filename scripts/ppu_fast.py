"""ppu_fast.py <recompiled_rc>: two things the console need not do, taken out of the lifted PPU code in place.
Run after ppu_regs.py. Running it again changes nothing.

Loads: vm_read* keeps two addresses away from the plain load: the raw SPU windows (from 0xE0000000) and the gcm
ref-poll word. The games ask for no raw SPU (sys_spu_initialize(6, 0)), and the ref word is the control register's
third word, read at displacement 8: only those loads, unless into a float register, keep the test (vm_read32), the rest become vm_reads*, a plain
load on the console. (A poll that got past it would still end: the present ticker publishes too.)

fmadds and its kin: the lifter computes them in double and rounds. When all three operands are single values one
single precision fma gives what the hardware gives (one rounding, not two). SINGLE holds the registers known to
hold such a value: forward over the function, a label takes what every way to it agrees on.

Stores: a store asks the page guard whether an SPU has ever reserved a line in its page. Stores off one base register
with no call, label or jump between them and within 4 KB ask once (VM_PAGE_GUARD of the lowest address: a page's mark
is also set when the page after it has one, runtime/spu/spu_coherency.c). Marks are never taken back, so asking a few
instructions earlier can only matter for the first reservation ever made in a page, as it already could."""
import re,sys,glob
D=sys.argv[1]
LD=re.compile(r'\bvm_read(8|16|32|64)\(')
HDR='''/* ppu_fast.py */
#ifdef __SWITCH__
PPU_HOT double ppu_fmadds_1(double a, double c, double b, int neg_b, int neg_res)
{
    const float r = __builtin_fmaf((float)a, (float)c, neg_b ? -(float)b : (float)b);
    if (neg_res && r != r) return (double)r;
    return (double)(neg_res ? -r : r);
}
#else
#define ppu_fmadds_1(a, c, b, nb, nr) ppu_fp_single(ppu_fmadd_core(a, c, b, nb, nr))
#endif
#ifdef __SWITCH__
#define VM_PAGE_GUARD(a) __atomic_load_n(&g_ppu_page_guard[(uint32_t)(a) >> 12], __ATOMIC_RELAXED)
#define VM_WRITEG(T, bits, swap) \\
PPU_MM_HOT void vm_writeg##bits##_mm(const ppu_mm* m, unsigned char g, uint64_t a, T v) \\
{ \\
    const uint32_t ea = (uint32_t)a; \\
    if (__builtin_expect(!g, 1)) __atomic_store_n((T*)(m->vb + ea), (T)swap(v), __ATOMIC_RELAXED); \\
    else vm_guard_st##bits(ea, v); \\
}
VM_WRITEG(uint8_t, 8, ) VM_WRITEG(uint16_t, 16, __builtin_bswap16)
VM_WRITEG(uint32_t, 32, __builtin_bswap32) VM_WRITEG(uint64_t, 64, __builtin_bswap64)
#define vm_writeg8(g, a, v)  vm_writeg8_mm(&_mm, g, a, v)
#define vm_writeg16(g, a, v) vm_writeg16_mm(&_mm, g, a, v)
#define vm_writeg32(g, a, v) vm_writeg32_mm(&_mm, g, a, v)
#define vm_writeg64(g, a, v) vm_writeg64_mm(&_mm, g, a, v)
#else
#define VM_PAGE_GUARD(a) 0
#define vm_writeg8(g, a, v)  vm_write8(a, v)
#define vm_writeg16(g, a, v) vm_write16(a, v)
#define vm_writeg32(g, a, v) vm_write32(a, v)
#define vm_writeg64(g, a, v) vm_write64(a, v)
#endif
'''
SETF=re.compile(r'(?<![\w.])_f(\d+) = ((?:[^;()]|\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\))*);')
MADD=re.compile(r'ppu_fp_single\(ppu_fmadd_core\(_f(\d+), _f(\d+), _f(\d+), ([01]), ([01])\)\)')
GOTO=re.compile(r'\bgoto (loc_\w+);'); LAB=re.compile(r'^(loc_\w+):;?'); ALL=(1<<32)-1
def single(e,S):
    e=e.strip()
    if e=='ftmp' or e.startswith(('ppu_fp_single(','ppu_fmadds_1(','ppu_frsp(','(double)(float)')): return 1
    m=re.fullmatch(r'-?_f(\d+)|fabs\(_f(\d+)\)|-fabs\(_f(\d+)\)',e)
    if m: return S>>int(m[1] or m[2] or m[3])&1
    m=re.fullmatch(r'\(_f\d+ >= 0\.0\) \? _f(\d+) : _f(\d+)',e)
    if m: return S>>int(m[1])&S>>int(m[2])&1
    return 0
def step(l,S):
    for m in SETF.finditer(l):
        b=1<<int(m[1]); S=S|b if single(m[2],S) else S&~b
    for m in re.finditer(r'&_f(\d+)\b',l):            # written through a pointer (or read: no matter)
        S&=~(1<<int(m[1]))
    # every write must have been understood
    k=len(re.findall(r'(?<![\w.])_f\d+ = ',l))
    if k!=len(SETF.findall(l)):
        for m in re.finditer(r'(?<![\w.])_f(\d+) = ',l): S&=~(1<<int(m[1]))
    return S
def flow(b):
    at={}                                             # label -> state, missing = not reached yet
    while 1:
        ch=0; S=0; live=1; pre=[]
        for l in b:
            m=LAB.match(l)
            if m:
                a=at.get(m[1])
                S=(S if live else ALL)&(ALL if a is None else a); live=live or a is not None
            pre.append(S if live else 0); 
            if not live: continue
            S=step(l,S)
            for t in GOTO.findall(l):
                o=at.get(t,ALL); n=o&S
                if t not in at or n!=o: at[t]=n; ch=1
            if re.match(r'\s*(goto loc_\w+;|return\b|PPU_JUMP)',l): live=0
        if not ch: return pre
ST=re.compile(r'\bvm_write(8|16|32|64)\((_g\d+) \+ (-?(?:0x[0-9A-Fa-f]+|\d+)),')
BRK=re.compile(r'^\w+:|\bgoto\b|\breturn\b|\(ctx\)|\(ctx,|\bps3_|\bppu_(?!fp|fm|fa|fs|fd|fr|vr)\w*\(|\bcase\b|\bvm_guard|\basm\b')
def stores(b):
    n=0; run={}; ins={}; rep={}
    def close(k):
        nonlocal n
        r=run.pop(k)
        if len(r)<2: return
        lo=min(o for _,_,o in r); v='_pg%d'%n; n+=1
        ins.setdefault(r[0][0],[]).append('        %s = VM_PAGE_GUARD(%s + %d);'%(v,k,lo))
        for i,at,_ in r: rep.setdefault(i,{})[at]=v
        add('stores grouped',len(r)); add('groups')
    for i,l in enumerate(b):
        if BRK.search(l):
            for k in list(run): close(k)
        ev=[(m.start(),0,m) for m in ST.finditer(l)]+[(m.start(),1,m) for m in re.finditer(r'(?<!\w)(_g\d+) (?:=|\+=|-=|\|=|&=) |&(_g\d+)\b',l)]
        for at,w,m in sorted(ev,key=lambda e:e[0]):
            if w:
                k=m[1] or m[2]
                if k in run: close(k)
                continue
            add('stores'); k=m[2]; o=int(m[3],0)
            if BRK.search(l): continue
            r=run.get(k)
            if r and max(o,*(x[2] for x in r))-min(o,*(x[2] for x in r))>4000: close(k); r=None
            if r is None: r=run[k]=[]
            r.append((i,at,o))
    for k in list(run): close(k)
    if not n: return b
    out=['    unsigned char '+', '.join('_pg%d'%i for i in range(n))+';']
    for i,l in enumerate(b):
        out+=ins.get(i,[])
        for at in sorted(rep.get(i,{}),reverse=True):
            m=ST.match(l,at); l=l[:at]+'vm_writeg%s(%s, '%(m[1],rep[i][at])+l[m.start(2):]
        out.append(l)
    return out
tot={}
def add(k,n=1): tot[k]=tot.get(k,0)+n
def body(b):
    if any('_f' in l and 'ppu_fmadd_core' in l for l in b):
        pre=flow(b)
        for i,l in enumerate(b):
            if 'ppu_fmadd_core' not in l: continue
            def r(m):
                add('fmadds')
                if not all(pre[i]>>int(m[k])&1 for k in (1,2,3)): return m[0]
                add('in single'); return 'ppu_fmadds_1(_f%s, _f%s, _f%s, %s, %s)'%m.groups()
            b[i]=MADD.sub(r,l)
    for i,l in enumerate(b):
        def r(m):
            add('loads')
            if m[1]=='32' and 'float ftmp' not in l and re.match(r'[^()]*\+ (0x0*8|8)\)',l[m.end():]): add('loads tested'); return m[0]
            return 'vm_reads%s('%m[1]
        if 'vm_read' in l: b[i]=LD.sub(r,l)
    return b if any('_pg0' in l for l in b) else stores(b)
for f in sorted(glob.glob(D+'/ppu_recomp_0*.cpp')):
    s=open(f,encoding='latin1',newline='\n').read(); L=s.split('\n'); out=[]; i=0
    if '/* ppu_fast.py */' not in s:
        k=next((j for j,l in enumerate(L) if l.startswith('/* Rotate helpers */')),None)
        assert k is not None,f
        L[k:k]=HDR.rstrip('\n').split('\n')
    while i<len(L):
        if re.match(r'(?:\w+ )*void func_\w+\(ppu_context\* ctx\)\s*\{',L[i]):
            j=i+1
            while L[j]!='}': j+=1
            out.append(L[i]); out+=body(L[i+1:j]); out.append('}'); i=j+1; add('functions')
        else: out.append(L[i]); i+=1
    t='\n'.join(out)
    if t!=s: open(f,'w',encoding='latin1',newline='\n').write(t)
print(D,tot)
