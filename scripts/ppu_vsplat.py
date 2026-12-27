"""ppu_vsplat.py <recompiled_rc>: shorter forms of two vector habits of the game's compiler, after ppu_regs.py.

  lvlx vN, then vspltw vN,vN,0   one float from anywhere, in all four lanes: a table lookup and a splat
                                 -> VMX_LVLX_SPLAT (ppu_vmx.h): a load that fills the lanes itself
  vspltw vN,..., then stvewx vN  the store picks its lane by address out of memory
                                 -> any lane will do, they are the same

Both only inside a straight run of statements, and only where nothing between touches vN. Results are the
same for every address. Can be run again on its own output."""
import re,sys,glob
LV=re.compile(r'^(\s*)\{ uint64_t ea = (.*); vmx_lvlx\(&_v(\d+), vm_base \+ \(uint32_t\)\(ea & ~0xFULL\), \(uint32_t\)\(ea & 0xF\)\); \}$')
SP=re.compile(r'^\s*\{ uint32_t\* d = \(uint32_t\*\)&_v(\d+); uint32_t val = \(\(uint32_t\*\)&_v(\d+)\)\[(\d)\]; d\[0\] = d\[1\] = d\[2\] = d\[3\] = val; \}$')
ST=re.compile(r'\{ uint32_t _e; memcpy\(&_e, \(const uint8_t\*\)&_v(\d+) \+ \(ea & 15\), 4\); VM_RAW_ST\(uint32_t, ea, _e\); \}')
END=re.compile(r'^\s*(loc_|goto|\}|return|case|default)|\bgoto\b|func_[0-9A-F]{8}\(|ps3_|lv2_|DRAIN|^#')
def has(l,n): return re.search(r'_v%s\b'%n,l) is not None
tot=[0,0]
for p in sorted(glob.glob(sys.argv[1]+'/ppu_recomp_0*.cpp')):
    b=open(p,'rb').read(); crlf=b'\r\n' in b; L=b.decode('latin-1').replace('\r\n','\n').split('\n')
    for i,l in enumerate(L):
        m=LV.match(l)
        if m:
            for j in range(i+1,min(i+40,len(L))):
                if END.search(L[j]): break
                if not has(L[j],m[3]): continue
                s=SP.match(L[j])
                if s and s[1]==s[2]==m[3] and s[3]=='0':
                    L[i]=f'{m[1]}{{ uint64_t ea = {m[2]}; VMX_LVLX_SPLAT(&_v{m[3]}, vm_base, ea); }}'; L[j]=''; tot[0]+=1
                break
            continue
        m=ST.search(l)
        if m:
            for j in range(i-1,max(i-40,0),-1):
                if END.search(L[j]): break
                if not has(L[j],m[1]): continue
                s=SP.match(L[j])
                if (s and s[1]==m[1]) or f'VMX_LVLX_SPLAT(&_v{m[1]},' in L[j]:
                    L[i]=l.replace(m[0],f'{{ uint32_t _e; memcpy(&_e, &_v{m[1]}, 4); VM_RAW_ST(uint32_t, ea, _e); }}'); tot[1]+=1
                break
    open(p,'wb').write('\n'.join(L).replace('\n','\r\n' if crlf else '\n').encode('latin-1'))
print('loads spread',tot[0],'stores',tot[1])
