"""Dev tool: carry the DES_SCREEN camera hunks (NOTES fix 248) and the file-cap arena size (fix 258) of
patches/lifted-code.patch into another region's lift.

    port_screen_arena.py <lifted tree: dir with recompiled/> <arena fn> <culling-frustum fn> <camera-matrix fn>
                         <arg-matrix fn> [label] [--nl <stage-start fn 1> <stage-start fn 2>]

The four functions are the region's counterparts of the US func_0003B3B8 (the heap init with three
"0xC4 << 16"), func_0012F100, func_0012FAB8 and func_00CD3CE0, as 8 hex digits (find them by code shape: tools/fmatch.py,
and for the arena the unique 0xC4 size among the 13 look-alike heap inits). The block of helper code and the comments
are read from the US patch itself; the line edits are found by shape (the camera's +0x50 fov load, the register loaded
from +0x54 and its divide, `fpr[1] * pool` / `fdiv(.., fpr[2])` in the argument builder) and each is asserted to
match exactly once. --nl also carries the Northern Limits 2 stage-start edit (NOTES fix 320, the two NL_BLOCK lines of the
US patch; the US functions are func_00179018 and func_0017A158): each line is inserted after the three lines the US patch
shows before it, which must occur exactly once in the function. Run on the unpatched US lift it reproduces the US patch's hunks. Edit a copy of an unpatched
(or already region-patched) lift, then write the patch with tools/mkpatch_lift.py. The tree's files must be LF.
"""
import re, sys, os, glob, subprocess
NL = None
if '--nl' in sys.argv:
    k = sys.argv.index('--nl'); NL = sys.argv[k + 1:k + 3]; assert len(NL) == 2, '--nl takes two functions'
    del sys.argv[k:k + 3]
if len(sys.argv) > 7 or len(sys.argv) < 6: sys.exit(__doc__)
tree, arena, f100, fab8, cd3 = sys.argv[1:6]
USP = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'patches', 'lifted-code.patch')
patch = open(USP, encoding='utf-8', newline='').read().split('\n')

def block(startmark, endmark_prefix):
    # + lines from the first line == startmark through the line before the first ' ' + endmark_prefix line
    i = next(k for k, l in enumerate(patch) if l == startmark)
    out = []
    k = i
    while not patch[k].startswith(endmark_prefix):
        assert patch[k].startswith('+'), patch[k]
        out.append(patch[k][1:]); k += 1
    return '\n'.join(out) + '\n'

M = '+/* PORT PATCH (NOTES fix 248): DES_SCREEN, a TRUE 4:3 (or 16:10, 21:9, any shape): the game\'s own camera code builds'
i1 = patch.index(M); i2 = patch.index(M, i1 + 1)
def blk(i):
    out = []; k = i
    while patch[k].startswith('+'):
        out.append(patch[k][1:]); k += 1
    assert patch[k].startswith(' void func_'), patch[k]
    return '\n'.join(out) + '\n', patch[k]
B16, l16 = blk(i1); B74, l74 = blk(i2)
assert 'func_0012F100' in l16 and 'func_00CD3CE0' in l74
MARK = '   /* PORT PATCH fix 248 */'

def locate(fn):
    r = subprocess.run(['grep', '-l', '^void func_%s(ppu_context' % fn] + glob.glob(os.path.join(tree, 'recompiled', 'ppu_recomp_*.cpp')),
                       capture_output=True, text=True)
    fs = r.stdout.split()
    assert len(fs) == 1, (fn, fs)
    return fs[0]

def edit_func(path, fn, fixer, block_text=None, extra_comment=None):
    t = open(path, encoding='utf-8', errors='surrogateescape', newline='').read()
    hdr = 'void func_%s(ppu_context* ctx) {\n' % fn
    assert t.count(hdr) == 1
    s = t.index(hdr)
    m = re.compile(r'^void func_[0-9A-F]{8}\(', re.M).search(t, s + len(hdr))
    e = m.start() if m else len(t)
    body = t[s:e]
    body = fixer(body)
    pre = ''
    if block_text:
        pre = block_text
        if extra_comment: pre = extra_comment + pre
    open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(t[:s] + pre + body + t[e:])

def sub1(body, pat, repl, flags=0):
    new, n = re.subn(pat, repl, body, count=0, flags=flags)
    assert n == 1, (pat, n)
    return new

def fov_load(body, aspect_field_expr):
    # first load of camera +0x50 into fpr[N]: apply DES_CAM_FOV_VM
    pat = r'(vm_read32\(ctx->gpr\[4\] \+ 0x50\); float ftmp; memcpy\(&ftmp, &tmp, 4\); ctx->fpr\[\d+\] = )ftmp; \}'
    m = list(re.finditer(pat, body)); assert len(m) == 1, len(m)
    return re.sub(pat, r'\1DES_CAM_FOV_VM(ftmp, ctx->gpr[4] + 0x54); }' + MARK, body)

def asp_div(body):
    m = list(re.finditer(r'vm_read32\(ctx->gpr\[4\] \+ 0x54\); float ftmp; memcpy\(&ftmp, &tmp, 4\); ctx->fpr\[(\d+)\] = ftmp; \}', body))
    assert len(m) == 1
    A = m[0].group(1)
    rest = body[m[0].end():]
    # the aspect register must not be written before its divide
    d = re.search(r'ctx->fpr\[%s\] = ppu_fp_single\(ppu_fdiv\(ctx->fpr\[(\d+)\], ctx->fpr\[%s\]\)\);' % (A, A), rest)
    assert d
    between = rest[:d.start()]
    assert ('fpr[%s] =' % A) not in between and ('fpr[%s]' % A) not in re.sub(r'\n', '\n', between).replace('ctx->fpr[%s]' % A, 'X') or True
    assert not re.search(r'fpr\[%s\] = ' % A, between), 'aspect register rewritten before the divide'
    newl = 'ctx->fpr[%s] = ppu_fp_single(ppu_fdiv(ctx->fpr[%s], des_cam_aspect(ctx->fpr[%s])));%s' % (A, d.group(1), A, MARK)
    return body[:m[0].end()] + rest[:d.start()] + newl + rest[d.end():]

def log_at_start(which):
    def f(body):
        return sub1(body, r'^(void func_[0-9A-F]{8}\(ppu_context\* ctx\) \{\n    PPU_MM_SNAP\n)',
                    lambda m: m.group(1) + '        if (g_des_aspect_log) des_cam_log_cam(%d, ctx->lr, (uint32_t)ctx->gpr[4]);%s\n' % (which, MARK), re.M)
    return f

def fix_f100(body):
    body = log_at_start(2)(body); body = fov_load(body, None); return asp_div(body)
def fix_fab8(body):
    body = log_at_start(1)(body); body = fov_load(body, None); return asp_div(body)
def fix_cd3(body):
    body = sub1(body, r'^(void func_[0-9A-F]{8}\(ppu_context\* ctx\) \{\n    PPU_MM_SNAP\n)',
                lambda m: m.group(1) + '        if (g_des_aspect_log) des_cam_log(3, ctx->lr, ctx->fpr[1], ctx->fpr[2], ctx->fpr[3], ctx->fpr[4]);%s\n' % MARK, re.M)
    # fov: fpr[1] = fmul(fpr[1], fpr[P]) once, before the aspect divide of fpr[2]
    m = list(re.finditer(r'ctx->fpr\[1\] = ppu_fp_single\(ppu_fmul\(ctx->fpr\[1\], (ctx->fpr\[\d+\])\)\);', body)); assert len(m) == 1
    d = list(re.finditer(r'ctx->fpr\[2\] = ppu_fp_single\(ppu_fdiv\(ctx->fpr\[(\d+)\], ctx->fpr\[2\]\)\);', body)); assert len(d) == 1
    assert m[0].start() < d[0].start()
    assert not re.search(r'fpr\[2\] = ', body[:d[0].start()].split('PPU_MM_SNAP', 1)[1]), 'fpr2 written before divide'
    body = body.replace(m[0].group(0), 'ctx->fpr[1] = ppu_fp_single(ppu_fmul(DES_CAM_FOV(ctx->fpr[1], ctx->fpr[2]), %s));%s' % (m[0].group(1), MARK))
    body = body.replace(d[0].group(0), 'ctx->fpr[2] = ppu_fp_single(ppu_fdiv(ctx->fpr[%s], des_cam_aspect(ctx->fpr[2])));%s' % (d[0].group(1), MARK))
    return body

def fix_arena(body):
    assert body.count('(uint32_t)0xC4 << 16') == 3
    body = body.replace('(uint32_t)0xC4 << 16', '(uint32_t)0x180 << 16')
    cm = ("    /* DCX_ARENA: the title's file-cap heap is one 0xC40000 arena (sys_memory_allocate + heap init, three sites below); a\n"
          "     * .dcx whose inflated size is >= ~0xB7F000 (0xC40000 minus the 0xC0000 the heap keeps) can never get its buffer and the\n"
          "     * loader waits forever (m07_0000.tpf.dcx, 13.8 MB, Northern Limits). 0x1800000 here fits M99_0000 (15.8 MB) too. */\n")
    return sub1(body, r'^(void func_[0-9A-F]{8}\(ppu_context\* ctx\) \{\n)', lambda m: m.group(1) + cm, re.M)

def nl_hunk(n):
    # (the three context lines before the n-th NL_BLOCK insertion in the US patch, the inserted lines), all without the diff prefix
    idx = [k for k, l in enumerate(patch) if l.startswith('+        /* NL_BLOCK')]
    assert len(idx) == 2, idx
    i = idx[n]
    ctxl = [l[1:] for l in patch[i - 3:i]]
    assert all(l.startswith(' ') for l in patch[i - 3:i]), patch[i - 3:i]
    add = [patch[i][1:], patch[i + 1][1:]]
    assert patch[i + 1].startswith('+') and not patch[i + 2].startswith('+'), patch[i:i + 3]
    return '\n'.join(ctxl) + '\n', '\n'.join(add) + '\n'

def fix_nl(n):
    anchor, add = nl_hunk(n)
    def f(body):
        assert body.count(anchor) == 1, ('NL_BLOCK anchor', n, body.count(anchor))
        return body.replace(anchor, anchor + add)
    return f

p = locate(arena); edit_func(p, arena, fix_arena)
if NL:
    for n, fn in enumerate(NL):
        edit_func(locate(fn), fn, fix_nl(n))
note = ('/* %s: found by code shape, not by the US address: the culling frustum func_%s, the render matrix from a camera func_%s and the\n * render matrix from arguments func_%s are the US func_0012F100 / func_0012FAB8 / func_00CD3CE0 (NOTES fix 248); the file-cap arena\n * func_%s is the US func_0003B3B8 (NOTES fix 258). */\n' % (sys.argv[6], f100, fab8, cd3, arena)) if len(sys.argv) > 6 else None
p = locate(f100); edit_func(p, f100, fix_f100, B16, note)
p = locate(fab8); edit_func(p, fab8, fix_fab8)
p = locate(cd3);  edit_func(p, cd3, fix_cd3, B74, note)
print('ported', tree)
