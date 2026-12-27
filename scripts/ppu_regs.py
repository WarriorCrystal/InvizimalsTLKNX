"""ppu_regs.py <recompiled> <out> [--poison]: the lifted PPU code with guest registers in locals.

The lifter keeps every guest register in ppu_context, and the compiler cannot drop any of those loads and
stores because each guest store might alias them. This pass rewrites the generated files so a function works
on locals and only synchronises with the context where somebody else looks at it.

Whole program:
  USEC(F)  registers F may read before writing when it is called (saves of callee-saved ones do not count)
  USEJ(F)  the same when F is jumped to in the middle of a function (they do count)
  MOD(F)   registers whose context value may differ after F returns; callee-saved ones F restores are not in it
  RET(F)   registers some caller still wants after F returns
Per call: flush dirty & (USEC | MOD & live after), reload MOD & live after. Per return: flush dirty & RET.
A register stays dirty across a call that may change it, unless it was flushed there: a later reload needs it.
Callee-saved registers a function saves and restores on every path ("pure") never reach the context: the caller's
value stays there, untouched, so neither the save nor the restore is needed.
Indirect calls, imports and system calls follow the ABI. CR is 32 one-bit locals, XER.CA one.
--poison: a register left behind on purpose is overwritten with a marker, and the callee-saved registers are
compared around every call. For testing the analysis."""
import re,sys,glob,os,collections,shutil
SRC,OUT=sys.argv[1:3]; POISON='--poison' in sys.argv
def bits(base,it): 
    r=0
    for i in it: r|=1<<(base+i)
    return r
G,F,V,C=0,32,64,96; CTR=1<<128; CA=1<<129; ALL=(1<<130)-1
CRV=bits(C,[*range(24,32),*range(0,12)]); CRS=bits(C,range(12,24)); CRALL=CRV|CRS
CS=bits(G,range(14,32))|bits(F,range(14,32))|bits(V,range(20,32))|CRS
VOL=bits(G,[0,*range(3,13)])|bits(F,range(14))|bits(V,range(20))|CRV|CTR|CA
ARGS=bits(G,range(0,13))|bits(F,range(1,14))|bits(V,range(2,14))|CTR
IMOD=VOL|bits(G,[2])
RESULT=bits(G,[1,2,3,4,13])|bits(F,range(1,5))|bits(V,[2])
def iter_bits(m):
    while m:
        l=m&-m; yield l.bit_length()-1; m^=l
REG=re.compile(r'ctx->(gpr|fpr|vr)\[(\d+)\]')
BASE={'gpr':G,'fpr':F,'vr':V}; PRE={'gpr':'_g','fpr':'_f','vr':'_v'}
NOSYNC=re.compile(r'\bppu_(mtfsf|mtfsb|mcrfs)\(ctx')
def nm(m): return ' '.join(('g','f','v','cr')[b//32]+str(b%32) if b<128 else ('ctr','ca')[b-128] for b in iter_bits(m))
class S:
    __slots__=('t','k','a','cond','use','de','succ','sv','rs','r1')   # text, kind, target, condition, uses, defs, label targets, saved reg, restored reg
unknown=collections.Counter()
def crx(t):
    """CR and XER in statement text -> bit locals. Returns text, uses, defs."""
    u=d=0
    m=re.search(r'uint32_t cr_val = \((a < b)\) \? 8 : \(a > b\) \? 4 : 2\) \| \(\(ctx->xer >> 31\) & 1u\); ctx->cr = \(ctx->cr & ~\(0xFu << (\d+)\)\) \| \(cr_val << \d+\);',t.replace('((a < b)','(a < b)',1)) if 'cr_val = ((a < b)' in t else None
    if m:
        s=int(m[2]); i=t.index('uint32_t cr_val'); j=t.index(';',t.index('ctx->cr = '))+1
        t=t[:i]+f'_k{s+3} = a < b; _k{s+2} = a > b; _k{s+1} = a == b; _k{s} = ctx->xer >> 31;'+t[j:]; return t,0,0xF<<(C+s)
    if 'cr_val = (a != a || b != b)' in t:
        s=int(re.search(r'cr_val << (\d+)',t)[1]); i=t.index('uint32_t cr_val'); j=t.index(';',t.index('ctx->cr = '))+1
        t=t[:i]+f'_k{s+3} = a < b; _k{s+2} = a > b; _k{s+1} = a == b; _k{s} = (a != a || b != b);'+t[j:]; return t,0,0xF<<(C+s)
    t2=t
    # XER.CA
    if 'ctx->xer' in t2:
        def ca(m):
            nonlocal d; d|=CA; return f'_ca = ({m[1]});'
        t2=re.sub(r'ctx->xer = \(ctx->xer & ~\(1u << 29\)\) \| \(\((.*?)\) \? \(1u << 29\) : 0u?\);',ca,t2)
        t2=re.sub(r'ctx->xer = \(ctx->xer & ~\(1u << 29\)\) \| \(\(uint32_t\)co << 29\);',lambda m:ca({1:'co != 0'}),t2)
        if '(ctx->xer >> 29) & 1' in t2: u|=CA; t2=t2.replace('(ctx->xer >> 29) & 1','(uint64_t)_ca')
        m=re.match(r'^(ctx->gpr\[\d+\] = (?:\(uint64_t\))?ppc_sra[wd]\()&ctx->xer(, .*\);)$',t2)
        if m: d|=CA; t2=f'{{ uint32_t _x = 0; {m[1]}&_x{m[2]} _ca = _x >> 29; }}'
        t2=re.sub(r'\(uint32_t\)\(\(ctx->xer >> 31\) & 1u\)','((ctx->xer >> 31) & 1u)',t2)
        if re.search(r'ctx->xer(?! >> 31)',t2):   # mfxer, mtxer
            u|=CA; d|=CA; t2='{ ctx->xer = (ctx->xer & ~(1u << 29)) | ((uint32_t)_ca << 29); '+t2+' _ca = (ctx->xer >> 29) & 1; }'
    if 'ctx->cr' not in t2: return t2,u,d
    m=re.search(r'uint32_t _c = \(_r < 0\) \? 8u : \(_r > 0\) \? 4u : 2u; _c \|= \(+(?:uint32_t\)\()?\(?ctx->xer >> 31\) & 1u\)+; ctx->cr = \(ctx->cr & 0x0FFFFFFFu\) \| \(_c << 28\);',t2)
    if m: t2=t2[:m.start()]+'_k31 = _r < 0; _k30 = _r > 0; _k29 = _r == 0; _k28 = ctx->xer >> 31;'+t2[m.end():]; return t2,u,d|0xF<<(C+28)
    m=re.search(r'ctx->cr = \(ctx->cr & ~0xF0u\) \| \(_c6 << 4\);',t2)
    if m: t2=t2[:m.start()]+'_k7 = (_c6 >> 3) & 1; _k6 = (_c6 >> 2) & 1; _k5 = (_c6 >> 1) & 1; _k4 = _c6 & 1;'+t2[m.end():]; d|=0xF<<(C+4)
    m=re.search(r'ctx->cr = \(ctx->cr & ~\(1u << \(31 - (\d+)\)\)\) \| \((.*) << \(31 - \d+\)\);',t2)
    if m: n=31-int(m[1]); t2=t2[:m.start()]+f'_k{n} = {m[2]};'+t2[m.end():]; d|=1<<(C+n)
    m=re.search(r'ctx->cr = \(ctx->cr & ~\(0xFu << 28\)\) \| \(_sc \? \(2u << 28\) : 0u\) \| \(\(ctx->xer >> 31\) << 28\);',t2)
    if m: t2=t2[:m.start()]+'_k31 = 0; _k30 = 0; _k29 = _sc != 0; _k28 = ctx->xer >> 31;'+t2[m.end():]; d|=0xF<<(C+28)
    def rd(m):
        nonlocal u; n=int(m[1]); u|=1<<(C+n); return f'(uint32_t)_k{n}'
    def rd2(m):
        nonlocal u; n=31-int(m[1]); u|=1<<(C+n); return f'(uint32_t)_k{n}'
    t2=re.sub(r'\(ctx->cr >> (\d+)\) & 1\b',rd,t2); t2=re.sub(r'\(ctx->cr >> \(31 - (\d+)\)\) & 1\b',rd2,t2)
    if 'ctx->cr' in t2:
        m=re.match(r'^ctx->gpr\[\d+\] = ctx->cr & 0x([0-9A-F]+)u;$',t2)
        mask=int(m[1],16) if m else 0xFFFFFFFF
        w='|'.join(f'((uint32_t)_k{n} << {n})' for n in range(32) if mask>>n&1)
        u|=mask<<C
        wr=re.search(r'ctx->cr\s*[|&]?=[^=]',t2)
        t2='{ uint32_t _cr = '+w+'; '+t2.replace('ctx->cr','_cr')+(' '+' '.join(f'_k{n} = (_cr >> {n}) & 1;' for n in range(32)) if wr else '')+' }'
        if wr: d|=CRALL
        else: d|=1<<200   # marks: a plain CR read
    return t2,u,d
def usedef(t):
    """Upward exposed uses and definitions, sub-statement by sub-statement."""
    u=d=0
    for p in t.split(';'):
        if 'ctx->' not in p: continue
        pu=pd=0
        for m in REG.finditer(p):
            b=1<<(BASE[m[1]]+int(m[2])); s,e=m.span(); after=p[e:e+4]; before=p[max(0,s-40):s]
            if m[1]=='vr':
                if re.search(r'(vmx_\w+\(|vm_raw_ld16\(|memset\(|ppu_vstu4\()&$',before): pd|=b
                elif re.search(r'\* ?d ?= ?\((uint\d+_t|float|int\d+_t)\*\)&$',before) or re.search(r'memcpy\((\(uint8_t\*\))?&$',before): pu|=b; pd|=b
                else: pu|=b
            elif re.match(r' = ',after): pd|=b
            elif re.match(r' [-+|&]=',after): pu|=b; pd|=b
            elif re.search(r'memcpy\(&$',before): pd|=b
            else: pu|=b
        if 'ctx->ctr' in p:
            if '--ctx->ctr' in p: pu|=CTR; pd|=CTR
            elif re.search(r'ctx->ctr = ',p): pd|=CTR
            else: pu|=CTR
        u|=pu&~d; d|=pd
    return u,d
def ren(t):
    t=REG.sub(lambda m:PRE[m[1]]+m[2],t); return re.sub(r'vm_read(\d+)\(_g1 \+',r'vm_reads\1(_g1 +',t.replace('ctx->ctr','_ctr'))
cache={}
def plain(t):
    c=cache.get(t)
    if c is None:
        t2,u1,d1=crx(t); u,d=usedef(t); c=cache[t]=(ren(t2),u|u1,d|d1)
    return c
R_CALL=re.compile(r'^(ctx->lr = 0x\w+; )?(func_[0-9A-F]+)\(ctx\); DRAIN_TRAMPOLINE\(ctx\);$')
R_ICALL=re.compile(r'^(ctx->lr = 0x\w+; )?(?:if \(1\) \{ )?(ps3_indirect_call(?:_to)?\(ctx[^;]*\);) DRAIN_TRAMPOLINE\(ctx\);(?: \})?$')
R_IJMP=re.compile(r'^\{ (ps3_indirect_call\(ctx\);)(?: DRAIN_TRAMPOLINE\(ctx\);)? return; \}$')
R_JUMP=re.compile(r'^\{ g_trampoline_fn = \(void\(\*\)\(void\*\)\)(func_[0-9A-F]+); return; \}$')
R_IF=re.compile(r'^if \((.*)\) (goto loc_[0-9A-F]+;|return;(?: /\*.*\*/)?|\{ g_tramp.*return; \}|\{ ps3_ind.*return; \})$')
SAVE_G=re.compile(r'^vm_write64\(ctx->gpr\[1\] \+ (-?0x[0-9A-F]+), ctx->gpr\[(\d+)\]\);$')
SAVE_F=re.compile(r'^\{ uint64_t tmp; memcpy\(&tmp, &ctx->fpr\[(\d+)\], 8\); vm_write64\(ctx->gpr\[1\] \+ (-?0x[0-9A-F]+), tmp\); \}$')
LOAD_G=re.compile(r'^ctx->gpr\[(\d+)\] = vm_read64\(ctx->gpr\[1\] \+ (-?0x[0-9A-F]+)\);$')
LOAD_F=re.compile(r'^\{ uint64_t tmp = vm_read64\(ctx->gpr\[1\] \+ (-?0x[0-9A-F]+)\); memcpy\(&ctx->fpr\[(\d+)\], &tmp, 8\); \}$')
R1_STU=re.compile(r'^vm_write64\(ctx->gpr\[1\] \+ -0x[0-9A-F]+, ctx->gpr\[1\]\); ctx->gpr\[1\] \+= (-?0x[0-9A-F]+);$')
R1_ADD=re.compile(r'^ctx->gpr\[1\] = ctx->gpr\[1\] \+ \(int64_t\)\((-?\w+)\);$')
CS_D=re.compile(r'^uint64_t _cs_(\d+) = ctx->gpr\[\1\];$'); CS_M=re.compile(r'^uint64_t _cs_(\d+) = vm_read64'); CS_R=re.compile(r'^ctx->gpr\[(\d+)\] = _cs_\1;$')
def classify(t):
    s=S(); s.t=t; s.a=None; s.cond=None; s.use=s.de=0; s.succ=(); s.sv=s.rs=s.r1=None; s.k='p'
    m=R_CALL.match(t)
    if m: s.k='call'; s.a=m[2]; s.t=m[1] or ''; return s
    m=R_ICALL.match(t)
    if m: s.k='icall'; s.t=(m[1] or ''); s.a=m[2]; s.use=0; return s
    m=R_IF.match(t); b=t
    if m:
        ct,s.use,s.de=plain(m[1]); s.cond=ct; b=m[2]
    if b.startswith('goto '): s.k='goto'; s.succ=(b[5:-1],); return s
    if b.startswith('return;'): s.k='ret'; return s
    m2=R_JUMP.match(b)
    if m2: s.k='jump'; s.a=m2[1]; return s
    m2=R_IJMP.match(b)
    if m2: s.k='ijmp'; s.a=m2[1]; return s
    if t.startswith('switch ('):
        s.k='sw'; s.succ=tuple(re.findall(r'goto (loc_[0-9A-F]+);',t)); s.use=CTR; assert 'default: ps3_indirect_call(ctx); return; }' in t,t[-90:]; return s
    if t=='lv2_syscall(ctx);': s.k='sys'; s.t=''; s.a=t; return s
    if re.match(r'^ps3_hle_call\(0x[0-9A-F]+u, ctx\); return;',t): s.k='hle'; return s
    if re.search(r'[(,] ?ctx[,)]',NOSYNC.sub('',t)): unknown[re.sub(r'\w*\d\w*','N',t)[:120]]+=1; s.k='full'; s.t=t; return s
    if t.startswith(('if ','for ','while ','}','{\n')) or t in('{','}'): unknown['?'+t[:100]]+=1
    s.t,s.use,s.de=plain(t)
    if 1<<200&s.de: s.de&=~(1<<200); s.k='mfcr'
    m=SAVE_G.match(t)
    if m: s.sv=(G+int(m[2]),int(m[1],16)); return s
    m=SAVE_F.match(t)
    if m: s.sv=(F+int(m[1]),int(m[2],16)); return s
    m=LOAD_G.match(t)
    if m: s.rs=(G+int(m[1]),int(m[2],16)); return s
    m=LOAD_F.match(t)
    if m: s.rs=(F+int(m[2]),int(m[1],16)); return s
    m=R1_STU.match(t) or R1_ADD.match(t)
    if m: s.r1=int(m[1],0); return s
    m=CS_D.match(t)
    if m: s.sv=(int(m[1]),None); return s
    m=CS_R.match(t)
    if m: s.rs=(int(m[1]),None); return s
    if s.de&2: s.r1='?'
    return s
class Fn: pass
FH=re.compile(r'^void __attribute__\(\(weak\)\) (func_[0-9A-F]+)\(ppu_context\* ctx\) \{')
files=sorted(glob.glob(SRC+'/ppu_recomp_0*.cpp')); funcs={}; layout=[]
for f in files:
    L=open(f,encoding='latin1',newline=None).read().split('\n'); i=0; out=[]
    while i<len(L):
        m=FH.match(L[i])
        if not m: out.append(L[i]); i+=1; continue
        fn=Fn(); fn.n=m[1]; fn.st=[]; fn.lab={}; fn.word=[]; i+=1
        while L[i].rstrip()!='}':
            t=L[i].strip(); i+=1
            if not t or t=='PPU_MM_SNAP': continue
            m=re.match(r'^(loc_[0-9A-F]+):;?$',t)
            if m: fn.lab.setdefault(m[1],len(fn.st)); continue
            if 'TODO: .word' in t: fn.word.append(len(fn.st))   # data the lifter took for code
            if (t.startswith('/*') and t.endswith('*/;') and t.count('/*')==1): continue
            fn.st.append(classify(t))
        i+=1; e=classify('return;'); e.t='end'
        if not fn.st or not (fn.st[-1].cond is None and fn.st[-1].k in('ret','jump','goto','ijmp','sw','hle')) or any(v==len(fn.st) for v in fn.lab.values()): fn.st.append(e)
        assert fn.n not in funcs,fn.n
        funcs[fn.n]=fn; out.append(fn)
    layout.append((f,out))
ported=set()
for p in glob.glob('port/*.cpp')+glob.glob('port/*.c'):
    if ('arena' in os.path.basename(p) and 'story' in SRC) or ('story' in os.path.basename(p) and 'arena' in SRC): continue
    s=open(p,encoding='latin1').read(); ported|=set(re.findall(r'^\s*(?:extern "C" )?void (func_[0-9A-F]+)\(ppu_context\*? ?\*?\w*\)\s*\{',s,re.M))
ported|={'func_004121AC'} if 'story' in SRC else {'func_0026ADE8'}   # MLAA_KICK_FUNC (port/mlaa_host.cpp, port/CMakeLists.txt)
print('host functions in port/:',sorted(ported&set(funcs)))
print('forms that synchronise everything:',unknown.most_common(12))
ENDK=('ret','jump','ijmp','hle')
def build(fn):
    st=fn.st; n=len(st); fn.succ=[]
    for i,s in enumerate(st):
        x=[fn.lab[l] for l in s.succ]
        if s.k in ENDK or s.k in('goto','sw'):
            if s.cond is not None: x.append(i+1)
        else: x.append(i+1)
        fn.succ.append(tuple(x))
        assert all(y<n for y in x),(fn.n,i,s.t)
    fn.calls=[i for i,s in enumerate(st) if s.k=='call']; fn.jumps=[i for i,s in enumerate(st) if s.k=='jump']
    # basic blocks
    lead={0}
    for i,x in enumerate(fn.succ):
        if x!=(i+1,): lead|=set(x); lead.add(i+1)
    lead=sorted(l for l in lead if l<n); fn.bb=[(a,b) for a,b in zip(lead,lead[1:]+[n])]; ix={a:k for k,(a,b) in enumerate(fn.bb)}
    fn.bs=[tuple(ix[y] for y in fn.succ[b-1]) for a,b in fn.bb]
    fn.bp=[[] for _ in fn.bb]
    for k,x in enumerate(fn.bs):
        for y in x: fn.bp[y].append(k)
for fn in funcs.values(): build(fn)
def purity(fn):
    """M[i]: callee-saved registers that may differ from their value at entry, before statement i."""
    st=fn.st; n=len(st); fn.M=[0]*n; slot={}; cs=set(); inn=[None]*len(fn.bb); inn[0]=(0,0); w=[0]; fn.saves=set(); fn.rest=set(); ex=0; seen=0
    while w:
        k=w.pop(); d,M=inn[k]; a,b=fn.bb[k]
        for i in range(a,b):
            s=st[i]; fn.M[i]|=M
            if s.sv and CS>>s.sv[0]&1 and not M>>s.sv[0]&1:
                r,o=s.sv
                if o is None: cs.add(r); fn.saves.add(i)
                elif d is not None and slot.setdefault(d+o,r)==r: fn.saves.add(i)
            if s.rs and CS>>s.rs[0]&1:
                r,o=s.rs
                if (o is None and r in cs) or (o is not None and d is not None and slot.get(d+o)==r): M&=~(1<<r); fn.rest.add(i); continue
            if s.r1 is not None: d=d+s.r1 if d is not None and s.r1!='?' else None
            M|=s.de&CS
            if s.k=='full': M|=CS
            if s.k in('ret','jump','ijmp','hle'): ex|=M
        for y in fn.bs[k]:
            v=inn[y]
            if v is None: nv=(d,M)
            else: nv=(d if d==v[0] else None,M|v[1])
            if nv!=v: inn[y]=nv; w.append(y)
    fn.dead={i for k,(a,b) in enumerate(fn.bb) if inn[k] is None for i in range(a,b)}   # code nothing reaches
    de=0
    for i,s in enumerate(st):
        if i not in fn.dead: de|=s.de
    fn.de=de; fn.pure=de&CS&~ex&~CRS&~bits(V,range(32))
    fn.junk=any(i not in fn.dead for i in fn.word)   # data behind the last return does no harm
    if any(s.k=='full' for s in st): fn.pure=0
    # registers with something that looks like a save to or a restore from the stack
    r=0
    for s in st:
        if s.rs: r|=1<<s.rs[0]
        elif s.sv: r|=1<<s.sv[0]
        elif '_cs_' in s.t and s.t.startswith('_g'): r|=s.de
        elif s.k=='p' and re.match(r'^_g\d+ = vm_read64\(_g1[12] \+ -0x',s.t): r|=s.de   # after an alloca: off the back chain
        elif s.k=='p' and re.match(r'^\{ uint64_t tmp = vm_read64\(_g1[12] \+ -0x',s.t): r|=s.de
        elif s.k=='p' and re.match(r'^(vm_write64\(_g1[12] \+ -0x|\{ uint64_t tmp; memcpy\(&tmp, &_f\d+, 8\); vm_write64\(_g1[12] \+ -0x)',s.t): r|=s.use&~0xFFFF
    x=y=0
    for s in st:
        if s.k=='p' and 'vm_raw_ld16(&_v' in s.t: x|=s.de
        elif s.k=='p' and 'vm_raw_st16(ea' in s.t: y|=s.use
    fn.restores=r|x&y&bits(V,range(20,32))
for fn in funcs.values(): purity(fn)
for fn in funcs.values(): fn.calls=[i for i in fn.calls if i not in fn.dead]; fn.jumps=[i for i in fn.jumps if i not in fn.dead]
called=collections.defaultdict(set); jumped=collections.defaultdict(set)
for fn in funcs.values():
    for i in fn.calls: called[fn.st[i].a].add(fn.n)
    for i in fn.jumps: jumped[fn.st[i].a].add(fn.n)
def ext(n): return n in ported or n not in funcs
def isreal(n): return n in called or (n in funcs and any(s.r1 is not None and s.r1!='?' and s.r1<0 for s in funcs[n].st[:40]))
real={n for n in set(called)|set(jumped) if isreal(n)}
USEC={}; USEJ={}; IARG=ARGS   # what an indirect call reads
def jt(T):   # what a jump to T reads
    if ext(T): return ARGS
    return USEC.get(T,0) if T in real else USEJ.get(T,0)
def suse(fn,i,s,mode):
    if i in fn.saves and (mode==0 or fn.pure>>s.sv[0]&1): return s.use&~(1<<s.sv[0])
    if s.k=='mfcr' and mode==0: return s.use&~(CRALL if bin(s.use&CRALL).count('1')==32 else 0)
    return s.use
def usein(fn,mode):
    st=fn.st; B=fn.bb; live=[0]*len(B); w=set(range(len(B)))
    while w:
        k=max(w); w.discard(k); a,b=B[k]; L=0
        for y in fn.bs[k]: L|=live[y]
        for i in range(b-1,a-1,-1):
            s=st[i]; kd=s.k
            if kd=='p' or kd=='mfcr' or kd=='goto' or kd=='sw' or kd=='ret':
                L=(L&~s.de)|suse(fn,i,s,mode)
            elif kd=='call': L|=ARGS if ext(s.a) else USEC.get(s.a,0)
            elif kd=='icall' or kd=='sys': L=(L&~VOL)|IARG
            elif kd=='jump': L=((L|jt(s.a))&~s.de)|s.use
            elif kd=='ijmp': L=((L|IARG)&~s.de)|s.use
            elif kd=='hle': L=IARG
            else: L=ALL
        if L!=live[k]:
            live[k]=L
            for p in fn.bp[k]: w.add(p)
    return live[0]
def fix():
    USEC.clear(); USEJ.clear(); w=collections.deque(funcs); inq=set(funcs)
    while w:
        n=w.popleft(); inq.discard(n); fn=funcs[n]
        c=usein(fn,0)&~CRV if n in real else usein(fn,0); j=usein(fn,1)
        if c!=USEC.get(n) or j!=USEJ.get(n):
            USEC[n]=c; USEJ[n]=j
            for x in (*called[n],*jumped[n]):
                if x not in inq: inq.add(x); w.append(x)
MOD={}
RCH={}
def rch(n,seen):
    if n in seen or ext(n): return 0
    seen.add(n); r=funcs[n].restores
    for i in funcs[n].jumps: r|=rch(funcs[n].st[i].a,seen)
    return r
def mod(n):
    fn=funcs[n]; m=fn.de&~fn.pure
    for i,s in enumerate(fn.st):
        if i in fn.dead: continue
        if s.k=='call' or s.k=='jump': m|=IMOD if ext(s.a) else MOD.get(s.a,0)
        elif s.k in('icall','sys','hle','ijmp','sw'): m|=IMOD
        elif s.k=='full': m|=ALL
    return m&~fn.keep&~2
for n,fn in funcs.items():
    fn.keep=rch(n,set())&CS
    if len(fn.st)<150 and fn.de>>14&0x3FFFF==0x3FFFF and not fn.saves: fn.keep=CS; print('longjmp:',n)
def fixmod():
    MOD.clear(); w=collections.deque(funcs); inq=set(funcs)
    while w:
        n=w.popleft(); inq.discard(n); m=mod(n)
        if m!=MOD.get(n):
            MOD[n]=m
            for x in (*called[n],*jumped[n]):
                if x not in inq: inq.add(x); w.append(x)
while True:
    fix(); fixmod(); ch=0
    for fn in funcs.values():
        for i in fn.calls:
            a=fn.st[i].a
            if not ext(a):
                bad=fn.pure&(USEC[a]&fn.M[i]|MOD[a])   # the callee reads it, or writes it: then the context changes
                if bad: fn.pure&=~bad; ch+=1
    print('pure registers taken back in',ch,'places')
    if not ch: break
roots=[(n,nm(fn.de&CS&~fn.keep&~fn.pure&~CRS)) for n,fn in funcs.items() if called.get(n) and not fn.junk and fn.de&CS&~fn.keep&~fn.pure&~CRS]
print(len(roots),'called functions change callee-saved registers:',roots[:12])
RET={n:RESULT for n in funcs}
# A register handed on to an indirect call further down is an argument the caller set, not a result of the call
# before it: RET is computed without those reads.
full=(USEC,USEJ); USEC={}; USEJ={}; IARG=ARGS&RESULT; fix()
def semlive(fn,rec):
    """An argument register an indirect call would read is not a result of the call before it.
    Registers wanted after each statement, returns included. rec(i, live after) is called for calls and jumps."""
    st=fn.st; B=fn.bb; R=RET[fn.n]; live=[0]*len(B); w=set(range(len(B)))
    def run(k,rc):
        a,b=B[k]; L=0
        for y in fn.bs[k]: L|=live[y]
        for i in range(b-1,a-1,-1):
            s=st[i]; kd=s.k
            if kd in('p','mfcr','goto','sw'): L=(L&~s.de)|suse(fn,i,s,1)
            elif kd=='ret': L=((L|R)&~s.de)|s.use
            elif kd=='call':
                if rc: rc(i,L)
                L|=ARGS if ext(s.a) else USEC[s.a]
            elif kd in('icall','sys'):
                if rc: rc(i,L)
                L=(L&~VOL)|ARGS&RESULT
            elif kd=='jump': L=((L|jt(s.a)|R)&~s.de)|s.use
            elif kd=='ijmp': L=((L|ARGS&RESULT|R)&~s.de)|s.use
            elif kd=='hle': L=ARGS&RESULT|R
            else: L=ALL
        return L
    while w:
        k=max(w); w.discard(k); L=run(k,None)
        if L!=live[k]:
            live[k]=L
            for p in fn.bp[k]: w.add(p)
    for k in range(len(B)): run(k,rec)
w=collections.deque(funcs); inq=set(funcs)
def grow(a,m):
    if ext(a) or not m&~RET[a]: return
    RET[a]|=m
    if a not in inq: inq.add(a); w.append(a)
while w:
    n=w.popleft(); inq.discard(n); fn=funcs[n]
    def rec(i,L):
        s=fn.st[i]
        if s.k=='call' and not fn.junk: grow(s.a,L)
    semlive(fn,rec)
    if not fn.junk:
        for i in fn.jumps: grow(fn.st[i].a,RET[n])
USEC,USEJ=full
q=collections.Counter()
for n,fn in funcs.items():
    if not fn.junk:
        for b in iter_bits(RET[n]&VOL&~RESULT): q[nm(1<<b)]+=1
print('junk functions',sum(f.junk for f in funcs.values()),'; volatile registers wanted by callers, functions:',q.most_common(60))
def ld(b):
    if b<32: return f'_g{b} = ctx->gpr[{b}];'
    if b<64: return f'_f{b-32} = ctx->fpr[{b-32}];'
    if b<96: return f'_v{b-64} = ctx->vr[{b-64}];'
    if b<128: return f'_k{b-96} = (ctx->cr >> {b-96}) & 1;'
    return '_ctr = ctx->ctr;' if b==128 else '_ca = (ctx->xer >> 29) & 1;'
def load(m): return ' '.join(ld(b) for b in iter_bits(m))
def store(m):
    r=[]
    for b in iter_bits(m&~CRALL):
        r.append(f'ctx->gpr[{b}] = _g{b};' if b<32 else f'ctx->fpr[{b-32}] = _f{b-32};' if b<64 else f'ctx->vr[{b-64}] = _v{b-64};' if b<96 else 'ctx->ctr = _ctr;' if b==128 else 'ctx->xer = (ctx->xer & ~(1u << 29)) | ((uint32_t)_ca << 29);')
    c=(m&CRALL)>>C
    if c: r.append(f'ctx->cr = (ctx->cr & 0x{0xFFFFFFFF&~c:08X}u) | '+' | '.join(f'((uint32_t)_k{n} << {n})' for n in iter_bits(c))+';')
    return ' '.join(r)
def spoil(m):
    if not POISON: return ''
    return ' '.join(f'ctx->gpr[{b}] = 0x5EAD0000BAD00000ull + {b};' if b<32 else f'ctx->fpr[{b-32}] = 1.2345e300;' if b<64 else f'memset(&ctx->vr[{b-64}], 0xD7, 16);' if b<96 else '' for b in iter_bits(m&~bits(G,[1,2,13])&~CS))
tot=collections.Counter()
def gen(fn):
    st=fn.st; B=fn.bb; R=RET[fn.n]; n=len(st); pure=fn.pure
    skip={i for i in fn.saves if pure>>st[i].sv[0]&1}|{i for i in fn.rest if pure>>st[i].rs[0]&1}
    U=[0 if i in skip else s.use for i,s in enumerate(st)]; D=[0 if i in skip else s.de for i,s in enumerate(st)]
    fk=[]
    for s in st:
        if s.k=='call': u,m=(ARGS,IMOD) if ext(s.a) else (USEC[s.a],MOD[s.a])
        elif s.k in('icall','sys'): u,m=ARGS,IMOD
        elif s.k=='full': u,m=ALL,ALL
        else: u=m=0
        fk.append((u|2 if m or s.k=='call' else u,m))
    for again in(0,1):
        # may be dirty, forwards
        din=[None]*len(B); din[0]=0; w=[0]; dirty=[0]*n
        while w:
            k=w.pop(); d=din[k]; a,b=B[k]
            for i in range(a,b):
                dirty[i]=d; u,m=fk[i]
                if fk[i]!=(0,0): d&=~u   # not m: a value nobody wanted right after the call was not written back there
                d|=D[i]
            for y in fn.bs[k]:
                v=din[y]; nv=d if v is None else v|d
                if nv!=v: din[y]=nv; w.append(y)
        def exitflush(i,s):
            d=(dirty[i]|D[i])&~pure
            if s.k=='ret': return d&(R|CS|2)
            if s.k=='jump': return d&(jt(s.a)|R|CS|2)
            return d&(ARGS|R|CS|2)
        live=[0]*len(B); after=[0]*n; w=set(range(len(B))); fl=[0]*n
        while w:
            k=max(w); w.discard(k); a,b=B[k]; L=0
            for y in fn.bs[k]: L|=live[y]
            for i in range(b-1,a-1,-1):
                s=st[i]; after[i]=L; kd=s.k
                if fk[i]!=(0,0):
                    u,m=fk[i]; fl[i]=dirty[i]&(u|(m&L)); L=(L&~m)|fl[i]
                elif kd in ENDK or kd=='sw':
                    fl[i]=exitflush(i,s); L=((L|fl[i])&~D[i])|U[i]
                else: L=(L&~D[i])|U[i]
            if L!=live[k]:
                live[k]=L
                for p in fn.bp[k]: w.add(p)
        # second round: what was written back at a call is clean after it
        if not again: fk=[(u|m&f,m) for (u,m),f in zip(fk,fl)]
    ent=live[0]; used=ent
    o=[]; at=collections.defaultdict(list)
    for l,i in fn.lab.items(): at[i].append(l)
    for i,s in enumerate(st):
        if i in fn.dead: continue
        for l in at.get(i,()): o.append(l+':;')
        if i in skip: tot['saves and restores gone']+=1; continue
        used|=U[i]|D[i]|fl[i]; kd=s.k; c=f'if ({s.cond}) ' if s.cond is not None else ''; ff=store(fl[i])
        if fl[i]: tot['flushed']+=bin(fl[i]).count('1')
        if kd in('call','icall','sys','full'):
            u,m=fk[i]; rl=m&after[i]; used|=rl; tot['reloaded']+=bin(rl).count('1'); tot['calls']+=1
            x=s.a if kd!='full' else s.t
            if kd=='call': x=f'{s.a}(ctx);'+(' DRAIN_TRAMPOLINE(ctx);' if ext(s.a) else '')
            if kd=='icall': x+=' DRAIN_TRAMPOLINE(ctx);'
            sp=spoil(dirty[i]&~fl[i]) if kd!='full' else ''
            ck=('PPU_CS_KEEP(',f' PPU_CS_SAME("{fn.n} -> {s.a}", 0x{(CS&~m)&0xFFFFFFFF:X}u));') if POISON and kd!='full' else ('','')
            t=' '.join(y for y in ((s.t if kd!='full' else ''),ff,sp,('{ PPU_CS_TAKE '+x+f' PPU_CS_SAME("{fn.n} {s.a[:20]}", 0x{(CS&~m)&0xFFFFFFFF:X}u) }}') if ck[0] else x,load(rl)) if y)
            o.append('        '+t)
        elif kd=='ret':
            sp=spoil((dirty[i]|D[i])&~fl[i]); o.append(f'        {c}{{ {ff} {sp} return; }}')
        elif kd=='jump':
            sp=spoil((dirty[i]|D[i])&~fl[i]); o.append(f'        {c}{{ {ff} {sp} PPU_JUMP({s.a}); }}')
        elif kd=='ijmp': o.append(f'        {c}{{ {ff} {s.a} DRAIN_TRAMPOLINE(ctx); return; }}')
        elif kd=='hle': o.append(f'        {ff} {s.t}')
        elif kd=='goto': o.append(f'        {c}goto {s.succ[0]};')
        elif kd=='sw': o.append('        '+s.t.replace('ctx->ctr','_ctr').replace('default: ps3',f'default: {ff} ps3'))
        else: o.append('        '+s.t)
    weak='__attribute__((weak)) ' if fn.n in ported else ''   # elsewhere it only keeps the compiler from inlining
    h=[f'void {weak}{fn.n}(ppu_context* ctx) {{','    PPU_MM_SNAP']
    for ty,b0,nn,p in(('uint64_t',G,32,'_g'),('double',F,32,'_f'),('ppu_vr',V,32,'_v'),('bool',C,32,'_k')):
        x=[f'{p}{b-b0}' for b in iter_bits(used&(0xFFFFFFFF<<b0))]
        if x: h.append(f'    {ty} '+', '.join(x)+';')
    if used&CTR: h.append('    uint64_t _ctr;')
    if used&CA: h.append('    bool _ca;')
    if ent: h.append('    '+load(ent)); tot['loaded at entry']+=bin(ent).count('1')
    tot['functions']+=1
    return '\n'.join(h+o+['}'])
os.makedirs(OUT,exist_ok=True)
hdr='''
/* scripts/ppu_regs.py */
#ifdef __clang__
#define PPU_JUMP(f) [[clang::musttail]] return f(ctx)
#else
#define PPU_JUMP(f) [[gnu::musttail]] return f(ctx)
#endif
/* Loads off the stack pointer. */
#ifdef __SWITCH__
#define vm_reads8(a)  vm_reads8_mm(&_mm, a)
#define vm_reads16(a) vm_reads16_mm(&_mm, a)
#define vm_reads32(a) vm_reads32_mm(&_mm, a)
#define vm_reads64(a) vm_reads64_mm(&_mm, a)
#else
#define vm_reads8  vm_read8
#define vm_reads16 vm_read16
#define vm_reads32 vm_read32
#define vm_reads64 vm_read64
#endif
#define PPU_CS_TAKE uint64_t _cc[18]; memcpy(_cc, &ctx->gpr[14], sizeof _cc);
#define PPU_CS_SAME(w, m) for (int _i = 0; _i < 18; _i++) if (((m) >> (14 + _i) & 1) && _cc[_i] != ctx->gpr[14 + _i]) { \\
    static int _n; if (_n++ < 3) fprintf(stderr, "[ppu-regs] r%d not kept: %s\\n", 14 + _i, w); }
'''
for f,out in layout:
    t='\n'.join(x if isinstance(x,str) else gen(x) for x in out)
    # ARM's own NaN rules are the PowerPC's: the first NaN operand, quieted; a positive default NaN; the payload cut
    # to the single fraction by a conversion. Only fnmadd must not flip a NaN's sign.
    t=t.replace('#ifndef PPU_FAST_FP\nPPU_HOT double ppu_fp_bin','#if !defined(PPU_FAST_FP) && !defined(__SWITCH__)\nPPU_HOT double ppu_fp_bin')
    t=t.replace('#ifndef PPU_FAST_FP\n    if (__builtin_expect(r != r, 0)) {','#ifdef __SWITCH__\n    if (neg_res && r != r) return r;\n#elif !defined(PPU_FAST_FP)\n    if (__builtin_expect(r != r, 0)) {')
    t=t.replace('    if (b != b) {\n        double q = ppu_fp_quiet(b);','#ifdef __SWITCH__\n    if (0) {\n#else\n    if (b != b) {\n#endif\n        double q = ppu_fp_quiet(b);')
    assert t.count('__SWITCH__')>=4,t.count('__SWITCH__')
    k=t.index('/* Rotate helpers */'); t=t[:k]+hdr+t[k:]
    p=os.path.join(OUT,os.path.basename(f))
    if not os.path.exists(p) or open(p,encoding='latin1',newline='\n').read()!=t: open(p,'w',encoding='latin1',newline='\n').write(t)
for f in os.listdir(SRC):
    if not re.match(r'ppu_recomp_0\d+\.cpp$',f): shutil.copy2(os.path.join(SRC,f),OUT)
print(dict(tot))
