"""spu_mp3_hook.py: let port/spu_mp3.c decode the MP3 granules of Story's sound.

In spu_recomp_rc.c of the decoder module (jobmod_5f3feee35d8b), the function at 0x12F08 (one granule:
scale factors, Huffman, stereo, IMDCT, filter bank) gets a wrapper that asks spu_mp3_granule first.
Run after scripts/spu_merge.py; a file already patched is left alone.
"""
import re
D = 'port/spu/jobmod_5f3feee35d8b_e11A88/'; N = 'jobmod_5f3feee35d8b_e11A88_spu_whole_00012F08'
s = open(D + 'spu_recomp_rc.c', newline='').read()
if 'spu_mp3_granule' in s: print('already patched'); raise SystemExit
defn = re.findall(r'^static __attribute__\(\(noinline\)\) void ' + N + r'\(spu_context\* ctx, uint32_t e_\) \{', s, re.M)
assert len(defn) == 1
at = s.index(defn[0]); end = s.index('\n}', at) + 2
body = s[at:end].replace(N + '(', N + '_lifted(', 1).replace('\r\n', '\n').replace('\n', '\r\n' if '\r\n' in s else '\n')
wrap = f'''
extern int spu_mp3_granule(spu_context* ctx, void (*lifted)(spu_context*, uint32_t));   /* spu_mp3_hook.py */
static __attribute__((noinline)) void {N}(spu_context* ctx, uint32_t e_) {{
        if (e_ == 0 && spu_mp3_granule(ctx, {N}_lifted)) return;
        {N}_lifted(ctx, e_);
}}'''
fwd = f'static void {N}(spu_context* ctx, uint32_t e_);\n' if not re.search(r'^static .*' + N + r'\(spu_context\* ctx, uint32_t e_\);', s, re.M) else ''
s = s[:at] + fwd + body + wrap + s[end:]
open(D + 'spu_recomp_rc.c', 'w', newline='').write(s); print('patched')
