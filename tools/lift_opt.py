#!/usr/bin/env python3
"""Post-lift code-generation passes for the PPU lifter's output (port/recompiled).

The lifter's text plus patches/lifted-code*.patch stays the single source of truth. This script
reads that tree and writes an optimised copy of it to another directory (project/CMakeLists.txt's
DS_LIFT_OPT builds from the copy), so the patches never see the rewritten text and
patch_sync.py's in-place update of port/recompiled keeps working.

Passes (all on by default; --passes a,b,c picks):
  drain  DRAIN_TRAMPOLINE after a call is one test of the thread-local trampoline pointer, with the
         loop out of line (ppu_drain_slow). The debug TOC-register check the patches added after
         every call is compiled only with -DDS_TOC_CHECK.
  mem    guest loads and stores test one byte of a 4 KB page-class table (runtime ppu_pgcls) instead of
         the per-function memory-model snapshot, range compare, poll-word compare, watch globals and
         SPU-reservation bitmap the lifter emits (ppu_recomp.h's ppu_mm). The out-of-line accessors
         still handle every access the table turns away, so behaviour is the same.
  so     XER.SO is never set in this code (no mtxer, no overflow-enabled op), so the `| (xer >> 31 & 1)`
         term of every compare's CR value is dropped.
  cs     the `vm_write64(r1+off, rN)` register-save stores the lifter's callee-saved pass (`_cs_N`
         locals) left dead: the slot is never read again in that function, the function has no tail
         into another fragment, and its restores all use `_cs_N`.
  noalias  each lifted function takes `ppu_context* __restrict ctx`: guest memory is a different object from
         the context, so a guest store no longer forces the registers it follows to be reloaded.
         Not for a function that calls something which reaches the thread's context by g_active_ctx instead of
         getting it as an argument (NOTES fix 394). ppu_stwcx32 looks for the reservation there: the compiler took
         `ctx->reserve_addr = ea` for dead, every stwcx. failed and the Windows build stood still at its first lock.
  cr     a compare that only feeds a conditional branch in the same function is compared directly
         instead of through a CR field in memory, and its `ctx->cr` store is dropped when the field is
         dead under the PowerPC ABI (CR0, CR1, CR5-7 are dead at calls and returns; CR2-4 are live at
         returns; trampoline tails, switches and the few functions that read a volatile field before
         writing it see all fields).

  vscr   (NOTES fix 240) the VMX float ops take VSCR by value only to test NJ, and no function in the tree
         writes VSCR (no mtvscr; the saturating ops only OR in SAT, through a pointer; contexts start at 0), so
         the value is the constant 0 and the denormal-flush selects fold away. Dropped for the whole tree when
         any chunk has a `ctx->vscr =`.
  vbyte  (NOTES fix 240) the lifter's byte loops for vperm, lvlx, lvrx, lvsl, vadduwm and vadduhm become helpers:
         a NEON table lookup / vector add on arm64, the same loops elsewhere. Bit-identical (tbl gives 0 for an
         index >= 16, as the loops' zero fill; lvrx at a 16-byte-aligned address still loads nothing).
  vsse   (NOTES fix 390) x86: the vector moves, logic, splats, shifts and permutes that the lifter writes as 4 or 8 byte
         pieces or byte loops become one SSE instruction each, and lvx / stvx one 16-byte access. A vector written
         in pieces made the next 16-byte load of it wait until every piece had reached the cache. Takes in vbyte's
         helpers too. Bit-identical; without SSSE3 the lifter's own forms. arm64: the same with NEON (NOTES fix 446).
  nan    (NOTES fix 240) fadd/fsub/fmul/fdiv and the fused multiply-adds test the result for NaN first and look
         at the operands only when it is one: a NaN operand always gives a NaN result, so what is returned (NaN
         priority, quieting, the default QNaN) is unchanged.
  tail   a tail transfer to another fragment (`{ g_trampoline_fn = func_X; return; }`, plain, conditional or a
         switch arm) becomes PPU_TAIL(func_X), and a switch's `default: ps3_indirect_call(ctx); return;`
         PPU_TAIL(ps3_indirect_call): with clang (and no DS_TOC_CHECK) a [[clang::musttail]] call, so the target
         runs on this function's frame instead of returning to the caller's DRAIN_TRAMPOLINE first; elsewhere the
         lifter's original code. When every chunk lost all of its trampoline writes (lift_opt_tail.h,
         LIFT_OPT_TAIL_NODRAIN) nothing in the tree sets g_trampoline_fn any more -- the runtime and project/ only
         ever clear it -- so DRAIN_TRAMPOLINE becomes nothing in those builds. The runtime's own drain loops (thread
         entry, ps3_indirect_call, ppu_drain_slow) stay. Needs the drain pass.

usage: lift_opt.py <src_dir> <dst_dir> [--passes drain,mem,so,cs,cr,noalias,vscr,vbyte,vsse,nan,tail] [-j N]
"""
import argparse
import glob
import os
import re
import sys
from multiprocessing import Pool

ALL_PASSES = ('drain', 'mem', 'so', 'cs', 'cr', 'noalias', 'vscr', 'vbyte', 'vsse', 'nan', 'tail')

# ---------------------------------------------------------------------------------------------
# ppu_recomp.h: the memory model
# ---------------------------------------------------------------------------------------------

MEM_START = 'typedef struct ppu_mm {'
MEM_END = '/* Outside a lifted function: a fresh copy per access. */'

MEM_V2 = r'''/* lift_opt.py memory model v2. One byte per 4 KB guest page (ppu_pgcls, runtime/ppu/ppu_loader.cpp)
 * says whether the page's loads (bit 0) and stores (bit 1) must take the out-of-line vm_read* /
 * vm_write*: the null page, the raw SPU windows, past the end of the mapping, the gcm ref-poll word's
 * page, every page while a diagnostic is armed, and each page holding a line an SPU reserved.
 * An access is then one shift, one byte test and the load or store itself. */
#if (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32) && !defined(__CYGWIN__) && !defined(PS3_NO_HIDDEN) && \
    !(defined(__linux__) && !defined(__ANDROID__))
/* Same shared object / executable as the runtime (PS3_HIDDEN in runtime/ppu/ppu_tls.h): hidden, so
 * -fPIC code reads them directly instead of through a GOT load. */
extern "C" __attribute__((visibility("hidden"))) uint8_t* vm_base;
extern "C" __attribute__((visibility("hidden"))) uint8_t ppu_pgcls[1u << 20];
#else
extern "C" uint8_t ppu_pgcls[1u << 20];
#endif
typedef struct ppu_mm { uint8_t* vb; } ppu_mm;
static inline ppu_mm ppu_mm_take(void)
{
    ppu_mm m;
    m.vb = vm_base;
    return m;
}
static inline int vm_mm_ok(const ppu_mm* m, uint32_t ea, uint32_t n)
{
    (void)m; (void)n;
    return !(ppu_pgcls[ea >> 12] & 1u);
}
static inline int vm_mm_st_ok(const ppu_mm* m, uint32_t ea, uint32_t n)
{
    (void)m; (void)n;
    return !(ppu_pgcls[ea >> 12] & 2u);
}
static inline uint8_t vm_read8_mm(const ppu_mm* m, uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_ok(m, ea, 1), 1)) return __atomic_load_n(m->vb + ea, __ATOMIC_RELAXED);
    return vm_read8(a);
}
static inline uint16_t vm_read16_mm(const ppu_mm* m, uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_ok(m, ea, 2), 1))
        return __builtin_bswap16(__atomic_load_n((const uint16_t*)(m->vb + ea), __ATOMIC_RELAXED));
    return vm_read16(a);
}
static inline uint32_t vm_read32_mm(const ppu_mm* m, uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_ok(m, ea, 4), 1))
        return __builtin_bswap32(__atomic_load_n((const uint32_t*)(m->vb + ea), __ATOMIC_RELAXED));
    return vm_read32(a);
}
static inline uint64_t vm_read64_mm(const ppu_mm* m, uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_ok(m, ea, 8), 1))
        return __builtin_bswap64(__atomic_load_n((const uint64_t*)(m->vb + ea), __ATOMIC_RELAXED));
    return vm_read64(a);
}
static inline void vm_write8_mm(const ppu_mm* m, uint64_t a, uint8_t v)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_st_ok(m, ea, 1), 1)) { __atomic_store_n(m->vb + ea, v, __ATOMIC_RELAXED); return; }
    vm_write8(a, v);
}
static inline void vm_write16_mm(const ppu_mm* m, uint64_t a, uint16_t v)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_st_ok(m, ea, 2), 1)) {
        __atomic_store_n((uint16_t*)(m->vb + ea), __builtin_bswap16(v), __ATOMIC_RELAXED); return; }
    vm_write16(a, v);
}
static inline void vm_write32_mm(const ppu_mm* m, uint64_t a, uint32_t v)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_st_ok(m, ea, 4), 1)) {
        __atomic_store_n((uint32_t*)(m->vb + ea), __builtin_bswap32(v), __ATOMIC_RELAXED); return; }
    vm_write32(a, v);
}
static inline void vm_write64_mm(const ppu_mm* m, uint64_t a, uint64_t v)
{
    const uint32_t ea = (uint32_t)a;
    if (__builtin_expect(vm_mm_st_ok(m, ea, 8), 1)) {
        __atomic_store_n((uint64_t*)(m->vb + ea), __builtin_bswap64(v), __ATOMIC_RELAXED); return; }
    vm_write64(a, v);
}
/* lvx / stvx: the quadword at ea (already & ~15) as two single-copy-atomic doublewords in guest byte
 * order, from the function's own copy of vm_base (the global is reloaded after every store). */
#if defined(PPU_VSSE) && (defined(__x86_64__) || defined(_M_X64))
/* vsse: an aligned 16-byte access is one single-copy-atomic access on every CPU with AVX, and on the others
 * no worse than the two halves below. */
static inline void vm_raw_ld16_mm(const ppu_mm* m, void* dst, uint64_t ea)
{
    _mm_storeu_si128((__m128i*)dst, _mm_load_si128((const __m128i*)(m->vb + (uint32_t)ea)));
}
static inline void vm_raw_st16_mm(const ppu_mm* m, uint64_t ea, const void* src)
{
    _mm_store_si128((__m128i*)(m->vb + (uint32_t)ea), _mm_loadu_si128((const __m128i*)src));
}
#elif defined(PPU_VSSE) && defined(__aarch64__)
/* vsse on arm64 (NOTES fix 446): one ldr / str of a q register. Each 8-byte half of an aligned one is single-copy atomic on
 * every arm64 CPU, which is what the two relaxed halves below are; volatile, so the access is neither split nor dropped. */
static inline void vm_raw_ld16_mm(const ppu_mm* m, void* dst, uint64_t ea)
{
    const uint8x16_t v = (uint8x16_t)*(const volatile uint8x16_t*)(m->vb + (uint32_t)ea);
    vst1q_u8((uint8_t*)dst, v);
}
static inline void vm_raw_st16_mm(const ppu_mm* m, uint64_t ea, const void* src)
{
    *(volatile uint8x16_t*)(m->vb + (uint32_t)ea) = vld1q_u8((const uint8_t*)src);
}
#else
static inline void vm_raw_ld16_mm(const ppu_mm* m, void* dst, uint64_t ea)
{
    const uint64_t* p = (const uint64_t*)(m->vb + (uint32_t)ea);
    const uint64_t lo = __atomic_load_n(p, __ATOMIC_RELAXED), hi = __atomic_load_n(p + 1, __ATOMIC_RELAXED);
    memcpy(dst, &lo, 8); memcpy((uint8_t*)dst + 8, &hi, 8);
}
static inline void vm_raw_st16_mm(const ppu_mm* m, uint64_t ea, const void* src)
{
    uint64_t lo, hi;
    memcpy(&lo, src, 8); memcpy(&hi, (const uint8_t*)src + 8, 8);
    uint64_t* p = (uint64_t*)(m->vb + (uint32_t)ea);
    __atomic_store_n(p, lo, __ATOMIC_RELAXED); __atomic_store_n(p + 1, hi, __ATOMIC_RELAXED);
}
#endif
'''


def opt_header(text):
    a = text.find(MEM_START)
    b = text.find(MEM_END)
    if a < 0 or b < 0 or b < a:
        raise SystemExit('lift_opt: ppu_recomp.h has no ppu_mm block to replace (lifter output changed?)')
    return text[:a] + MEM_V2 + text[b:]


# ---------------------------------------------------------------------------------------------
# chunk files
# ---------------------------------------------------------------------------------------------

DRAIN_RE = re.compile(
    r'#define DRAIN_TRAMPOLINE\(ctx\) do \{ \\\n'
    r'    while \(g_trampoline_fn\) \{ \\\n'
    r'        void\(\*_tf\)\(void\*\) = g_trampoline_fn; \\\n'
    r'        g_trampoline_fn = 0; \\\n'
    r'        _tf\(\(void\*\)\(ctx\)\); \\\n'
    r'    \} \\\n'
    r'(?P<toc>    \{ const uint32_t _toc_r2 = .*?\} \\\n)?'
    r'\} while\(0\)\n')

DRAIN_NEW_TAIL_ANCHOR = '''    if (__builtin_expect(g_trampoline_fn != 0, 0)) ppu_drain_slow((void*)(ctx)); \\
} while(0)
#endif
'''
DRAIN_NEW = '''extern "C" void ppu_drain_slow(void*);
#ifdef DS_TOC_CHECK
#define DRAIN_TRAMPOLINE(ctx) do { \\
    if (__builtin_expect(g_trampoline_fn != 0, 0)) ppu_drain_slow((void*)(ctx)); \\
%s} while(0)
#else
#define DRAIN_TRAMPOLINE(ctx) do { \\
    if (__builtin_expect(g_trampoline_fn != 0, 0)) ppu_drain_slow((void*)(ctx)); \\
} while(0)
#endif
'''

# tail: musttail fragment transfers. Goes right after DRAIN_NEW (needs g_trampoline_fn and the drain macro).
TAIL_HDR = 'lift_opt_tail.h'
TAIL_DEFS = '''/* lift_opt.py tail pass. PPU_TAIL(f): continue in fragment f on this frame. LIFT_OPT_TAIL_NODRAIN (lift_opt_tail.h)
 * is 1 when no chunk kept a write of g_trampoline_fn; the runtime and project/ only clear it. */
#include "lift_opt_tail.h"
#if defined(__cplusplus) && defined(__clang__) && defined(__has_cpp_attribute) && !defined(DS_TOC_CHECK)
#if __has_cpp_attribute(clang::musttail)
#define PPU_TAIL_MUST 1
#endif
#endif
#ifdef PPU_TAIL_MUST
#define PPU_TAIL(f) [[clang::musttail]] return f(ctx)
#define PPU_TAIL_ICALL(f) [[clang::musttail]] return f(ctx)
#if LIFT_OPT_TAIL_NODRAIN
#undef DRAIN_TRAMPOLINE
#define DRAIN_TRAMPOLINE(ctx) do { } while (0)
#endif
#else
#define PPU_TAIL(f) do { g_trampoline_fn = (void(*)(void*))f; return; } while (0)
#define PPU_TAIL_ICALL(f) do { f(ctx); return; } while (0)
#endif
'''
TAIL_TRAMP_RE = re.compile(r'\{ g_trampoline_fn = \(void\(\*\)\(void\*\)\)(func_[0-9A-Fa-f]+); return; \}')
TAIL_ICALL_RE = re.compile(r'(default: )ps3_indirect_call\(ctx\); return;')
# any write of g_trampoline_fn other than clearing it
TRAMP_WRITE_RE = re.compile(r'g_trampoline_fn\s*=(?!=)(?!\s*(?:0|nullptr|NULL)\s*[;)])')
SETJMP_MARK = 'DS_SETJMP('


def opt_tail(lines):
    """lines: one lifted function's body."""
    out = []
    for l in lines:
        if 'g_trampoline_fn' in l:
            l = TAIL_TRAMP_RE.sub(r'{ PPU_TAIL(\1); }', l)
        if 'default: ps3_indirect_call(ctx); return;' in l:
            l = TAIL_ICALL_RE.sub(r'\1PPU_TAIL_ICALL(ps3_indirect_call);', l)
        out.append(l)
    return out


def tail_left(text):
    """Writes of g_trampoline_fn a chunk still has (outside the PPU_TAIL fallback, which is not in the text yet)."""
    return len(TRAMP_WRITE_RE.findall(text))


# ---------------------------------------------------------------------------------------------
# per-function passes
# ---------------------------------------------------------------------------------------------

# weak before or after `void`: some tools that make lifted functions weak write it in front (from pull request 79)
FDEF_RE = re.compile(r'^(?:__attribute__\(\(weak\)\) )?void (?:__attribute__\(\(weak\)\) )?(func_[0-9A-Fa-f]+)\(ppu_context\* ctx\) \{$')

# --- cs: dead callee-saved register spills ---------------------------------------------------
CS_DECL_RE = re.compile(r'^\s+uint64_t _cs_(\d+) = ctx->gpr\[\1\];$')
CS_REST_RE = re.compile(r'^\s+ctx->gpr\[(\d+)\] = _cs_\1;$')
CS_SAVE_RE = re.compile(r'^(\s+)vm_write64\(ctx->gpr\[1\] \+ (-?0x[0-9A-Fa-f]+|-?\d+), ctx->gpr\[(\d+)\]\);$')
R1_OFF_RE = re.compile(r'ctx->gpr\[1\] \+ (?:\(int64_t\)\()?(-?0x[0-9A-Fa-f]+|-?\d+)\)?')


STDU_RE = re.compile(r'vm_write64\(ctx->gpr\[1\] \+ (-0x[0-9A-Fa-f]+), ctx->gpr\[1\]\); ctx->gpr\[1\] \+= \1;')
R1_WRITE_RE = re.compile(r'ctx->gpr\[1\] (?:=|\+=|-=)(?!=)')
EPI_RE = re.compile(r'^\s*ctx->gpr\[1\] = ctx->gpr\[1\] \+ \(int64_t\)\((0x[0-9A-Fa-f]+|\d+)\);$')
ENDS_PROLOGUE_RE = re.compile(r'^loc_|goto |return|g_trampoline_fn|\(ctx\)|\(ctx,|, ctx\)|switch ')


def opt_cs(lines):
    """lines: the function's body lines (between the header and the closing brace).

    Drops `vm_write64(r1 + off, rN)` for a callee-saved rN when it is the register save of the frame the
    function itself builds: `off` is exactly the slot the PowerPC ABI gives rN (frame size - 8 * (32 - N)),
    the store sits in the straight-line prologue (before the first call, label, branch or return, so it
    is not an outgoing stack argument), the lifter already replaced every restore of rN with `_cs_N`,
    and nothing else in the function touches those 8 bytes."""
    decls = set()
    for l in lines:
        m = CS_DECL_RE.match(l)
        if m:
            decls.add(int(m.group(1)))
    if not decls:
        return lines
    for l in lines:
        # a tail into another fragment, or any indirect transfer, may continue in code that restores
        # these registers from the slots
        if 'g_trampoline_fn = ' in l or 'ps3_indirect_call' in l:
            return lines
    restored = set()
    frame = 0
    n_stdu = 0
    for l in lines:
        m = CS_REST_RE.match(l)
        if m:
            restored.add(int(m.group(1)))
        m = STDU_RE.search(l)
        if m:
            frame = -int(m.group(1), 0)
            n_stdu += 1
    if n_stdu > 1:
        return lines
    for l in lines:
        if STDU_RE.search(l):
            continue
        if R1_WRITE_RE.search(l):
            # the only other write to r1 allowed is the epilogue `r1 = r1 + frame`
            m = EPI_RE.search(l)
            if not m or int(m.group(1), 0) != frame:
                return lines
    saves = {}   # line index -> (offset, reg)
    for i, l in enumerate(lines):
        if ENDS_PROLOGUE_RE.search(l.strip()):
            break
        m = CS_SAVE_RE.match(l)
        if m:
            reg = int(m.group(3))
            off = int(m.group(2), 0)
            if 14 <= reg <= 31 and reg in decls and reg in restored and off == frame - 8 * (32 - reg):
                saves[i] = (off, reg)
    if not saves:
        return lines
    seen = []   # (line index, offset) of every r1-relative offset mentioned
    for i, l in enumerate(lines):
        if 'ctx->gpr[1]' not in l:
            continue
        for m in R1_OFF_RE.finditer(l):
            seen.append((i, int(m.group(1), 0)))
    drop = set()
    for i, (off, reg) in saves.items():
        # every other mention of an offset within 8 bytes (any access width), whatever its kind
        # (read, write, address taken), keeps the store
        if any(j != i and abs(o - off) < 8 for j, o in seen):
            continue
        drop.add(i)
    if not drop:
        return lines
    return [l for i, l in enumerate(lines) if i not in drop]


# --- cr: compare+branch fusion and dead CR stores ---------------------------------------------
CMP_RE = re.compile(
    r'^\{ (u?int(?:32|64)_t) a = (.+?); \1 b = (.+?); uint32_t cr_val = '
    r'\(\(a < b\) \? 8 : \(a > b\) \? 4 : 2\)(?: \| \(\(ctx->xer >> 31\) & 1u\))?; '
    r'ctx->cr = \(ctx->cr & ~\(0xFu << (\d+)\)\) \| \(cr_val << \4\); \}$')
OPERAND_RE = re.compile(r'^\((?:u?int(?:8|16|32|64)_t)\)(?:\((?:u?int(?:8|16|32|64)_t)\))?'
                        r'(?:ctx->gpr\[(\d+)\]|-?0x[0-9A-Fa-f]+|-?\d+)$')
FCMP_RE = re.compile(r'^\{ double a = .*cr_val = .*ctx->cr = \(ctx->cr & ~\(0xFu << (\d+)\)\) \| \(cr_val << \1\); \}$')
BR_RE = re.compile(r'^if \(\((!)?\(\(ctx->cr >> (\d+)\) & 1\)\)\) (?:goto (loc_[0-9A-Fa-f]+);|return;)$')
BR_RE2 = re.compile(r'^if \(\(\(ctx->cr >> (\d+)\) & 1\)\) (?:goto (loc_[0-9A-Fa-f]+);|return;)$')
GOTO_RE = re.compile(r'^goto (loc_[0-9A-Fa-f]+);$')
CALL_RE = re.compile(r'\(ctx\)|\(ctx,|, ctx\)')
GPR_WRITE_RE = re.compile(r'ctx->gpr\[(\d+)\]\s*(?:=|\+=|-=|\|=|&=|\^=|<<=|>>=|\*=)(?!=)')
GPR_ADDR_RE = re.compile(r'&ctx->gpr\[')
MFCR_RE = re.compile(r'^ctx->gpr\[\d+\] = ctx->cr(?: & 0x[0-9A-Fa-f]+u?)?;$')
CR_WHDR_RE = re.compile(r'ctx->cr = \(ctx->cr & (~\(0xFu << (\d+)\)|~?0x[0-9A-Fa-f]+u?)\) \|')
CR_RD_RE = re.compile(r'ctx->cr >> (?:\((\d+) - (\d+)\)|(\d+))')
ALLF = 0xFF
# field index f = (28 - shift) / 4: CR0 = f 0 ... CR7 = f 7. Volatile under the PowerPC ABI: CR0, CR1, CR5, CR6, CR7.
VOLATILE = 0b11100011
NONVOL = 0b00011100
CR6 = 1 << 6


def _fields_of_mask(m):
    ks = 0
    for f in range(8):
        if ((m >> (28 - 4 * f)) & 0xF) == 0:
            ks |= 1 << f
    return ks


def _cr_other(s):
    """A line that touches ctx->cr and is not a recognised compare or branch:
    (fields it fully overwrites, fields it reads, whether it writes ctx->cr in a way not modelled)."""
    kills, uses = 0, 0
    rest = s
    weird = False
    m = CR_WHDR_RE.search(rest)
    if m:
        t = m.group(1)
        if t.startswith('~(0xFu <<'):
            mask = ~(0xF << int(m.group(2))) & 0xFFFFFFFF
        elif t.startswith('~'):
            mask = ~int(t[1:].rstrip('u'), 16) & 0xFFFFFFFF
        else:
            mask = int(t.rstrip('u'), 16) & 0xFFFFFFFF
        kills = _fields_of_mask(mask)
        for f in range(8):
            # a nibble that is neither kept (0xF) nor cleared (0) is a partial write: forget everything
            if ((mask >> (28 - 4 * f)) & 0xF) not in (0, 0xF):
                return 0, ALLF, True
        rest = rest[:m.start()] + rest[m.end():]
    elif 'ctx->cr =' in rest or 'ctx->cr |=' in rest or 'ctx->cr &=' in rest or 'ctx->cr ^=' in rest:
        weird = True                       # single-bit CR logical ops and anything else: forget everything
        return 0, ALLF, True
    for mm in CR_RD_RE.finditer(rest):
        if mm.group(3) is not None:
            k = int(mm.group(3))
        else:
            k = int(mm.group(1)) - int(mm.group(2))
        uses |= 1 << ((31 - k) // 4)
    rest2 = CR_RD_RE.sub('', rest)
    if 'ctx->cr' in rest2:
        if re.search(r'ctx->cr\s*(?:=|\|=|&=|\^=|<<=|>>=)(?!=)', rest2):
            weird = True                   # a second write on the same line that is not modelled
        return kills, ALLF, weird
    return kills, uses, weird


class _Node:
    __slots__ = ('kind', 'line', 'f', 'T', 'A', 'B', 'regs', 'neg', 'bit', 'target', 'kills', 'uses',
                 'writes', 'exit_use', 'succ', 'fused', 'defs_in')

    def __init__(self, kind, line):
        self.kind = kind
        self.line = line
        self.f = self.T = self.A = self.B = None
        self.regs = ()
        self.neg = False
        self.bit = 0
        self.target = None
        self.kills = 0
        self.uses = 0
        self.writes = ()
        self.exit_use = 0
        self.succ = None
        self.fused = None
        self.defs_in = None


LABEL_RE = re.compile(r'^(loc_[0-9A-Fa-f]+):\s*(.*)$')
CALL_EXACT_RE = re.compile(r'^(?:ctx->lr = (?:0x[0-9A-Fa-f]+|\d+); )?(?:(func_[0-9A-Fa-f]+)|ps3_indirect_call)\(ctx\); DRAIN_TRAMPOLINE\(ctx\);$')
SYSCALL_RE = re.compile(r'^lv2_syscall\(ctx\);$')
PTAIL_RE = re.compile(r'^\{ g_trampoline_fn = \(void\(\*\)\(void\*\)\)func_[0-9A-Fa-f]+; return; \}$')
COND_GOTO_RE = re.compile(r'^if \(([^{};]*)\) goto (loc_[0-9A-Fa-f]+);$')
COND_RET_RE = re.compile(r'^if \(([^{};]*)\) return;$')
GOTO_TARGETS_RE = re.compile(r'goto (loc_[0-9A-Fa-f]+)')
OPAQUE_GPR_RE = re.compile(r'&ctx->gpr|ctx->gpr\[(?!\d+\])|ctx->gpr(?!\[)')


def _strip_comments(lines):
    """Yield (index, text) with comments removed; lines that are only comment are skipped."""
    in_cmt = False
    for idx, raw in enumerate(lines):
        t = raw
        out = ''
        while t:
            if in_cmt:
                k = t.find('*/')
                if k < 0:
                    t = ''
                    break
                t = t[k + 2:]
                in_cmt = False
                continue
            k = t.find('/*')
            k2 = t.find('//')
            if k2 >= 0 and (k < 0 or k2 < k):
                out += t[:k2]
                t = ''
                break
            if k < 0:
                out += t
                t = ''
                break
            out += t[:k]
            t = t[k + 2:]
            in_cmt = True
        out = out.strip()
        if out:
            yield idx, out


def opt_cr(lines, exposed):
    """lines: body lines. Returns the rewritten lines. `exposed` = names of functions whose entry reads a volatile CR
    field (direct calls to them see all fields)."""
    if not any('cr_val' in l for l in lines):
        return lines
    nodes = []          # classified lines, in order
    label_at = {}
    n_cmp = 0
    for idx, s in _strip_comments(lines):
        m = LABEL_RE.match(s)
        if m:
            nd = _Node('label', idx); nd.target = m.group(1)
            label_at[m.group(1)] = len(nodes)
            nodes.append(nd)
            s = m.group(2).strip()
            if not s:
                continue
        nd = None
        m = CMP_RE.match(s)
        if m:
            T, X, Y, sh = m.group(1), m.group(2), m.group(3), int(m.group(4))
            mx, my = OPERAND_RE.match(X), OPERAND_RE.match(Y)
            nd = _Node('cmp', idx)
            nd.f = (28 - sh) // 4
            nd.kills = 1 << nd.f
            if mx and my and sh % 4 == 0:
                nd.T, nd.A, nd.B = T, X, Y
                nd.regs = tuple(int(g) for g in (mx.group(1), my.group(1)) if g is not None)
            n_cmp += 1
            nodes.append(nd)
            continue
        m = FCMP_RE.match(s)
        if m:
            nd = _Node('cmp', idx)
            nd.f = (28 - int(m.group(1))) // 4
            nd.kills = 1 << nd.f
            nodes.append(nd)
            continue
        m = BR_RE.match(s)
        neg = False
        if m:
            neg, k, tgt = m.group(1) is not None, int(m.group(2)), m.group(3)
        else:
            m = BR_RE2.match(s)
            if m:
                k, tgt = int(m.group(1)), m.group(2)
        if m:
            nd = _Node('br', idx)
            nd.neg = neg
            nd.bit = k % 4                      # within the field: 3 LT, 2 GT, 1 EQ, 0 SO
            nd.f = (31 - k) // 4
            nd.uses = 1 << nd.f
            nd.target = tgt
            nodes.append(nd)
            continue
        writes = tuple(int(x) for x in GPR_WRITE_RE.findall(s))
        if 'ctx->cr' in s:
            if MFCR_RE.match(s):
                nd = _Node('mfcr', idx); nd.uses = ALLF
            elif 'goto' in s or 'return' in s or CALL_RE.search(s) or '{' in s and ('if' in s or 'else' in s):
                nd = _Node('complex', idx); nd.uses = ALLF
                nd.target = GOTO_TARGETS_RE.findall(s)
            else:
                nd = _Node('crother', idx)
                nd.kills, nd.uses, weird = _cr_other(s)
                nd.exit_use = 1 if weird else 0         # reused: 1 = writes ctx->cr in a way not modelled
            nd.writes = writes
            nodes.append(nd)
            continue
        if s.startswith('switch ('):
            nd = _Node('switch', idx)
            nd.uses = ALLF
            nd.target = GOTO_TARGETS_RE.findall(s)
            nodes.append(nd)
            continue
        m = GOTO_RE.match(s)
        if m:
            nd = _Node('goto', idx); nd.target = m.group(1)
            nodes.append(nd)
            continue
        if s == 'return;':
            nd = _Node('ret', idx); nd.uses = NONVOL
            nodes.append(nd)
            continue
        if PTAIL_RE.match(s):
            nd = _Node('ptail', idx); nd.uses = ALLF
            nodes.append(nd)
            continue
        m = CALL_EXACT_RE.match(s)
        if m or SYSCALL_RE.match(s):
            nd = _Node('call', idx)
            nd.uses = ALLF if (m and m.group(1) in exposed) else CR6
            nd.kills = VOLATILE
            nd.writes = writes
            nodes.append(nd)
            continue
        m = COND_GOTO_RE.match(s)
        if m and not CALL_RE.search(m.group(1)) and '*ctx' not in s and not OPAQUE_GPR_RE.search(s):
            nd = _Node('cgoto', idx); nd.target = [m.group(2)]
            nd.writes = writes
            nodes.append(nd)
            continue
        m = COND_RET_RE.match(s)
        if m and not CALL_RE.search(m.group(1)) and '*ctx' not in s and not OPAQUE_GPR_RE.search(s):
            nd = _Node('cret', idx); nd.uses = NONVOL
            nd.writes = writes
            nodes.append(nd)
            continue
        if ('goto ' in s or 'return' in s or CALL_RE.search(s) or '*ctx' in s or OPAQUE_GPR_RE.search(s)
                or 'g_trampoline_fn' in s):
            # anything else that can transfer control, call out, or write registers in a way not modelled:
            # all CR fields are live here, and no compare operand survives it
            nd = _Node('complex', idx); nd.uses = ALLF
            nd.target = GOTO_TARGETS_RE.findall(s)
            nodes.append(nd)
            continue
        if writes:
            nd = _Node('plain', idx); nd.writes = writes
            nodes.append(nd)
        continue
    if n_cmp == 0:
        return lines
    n = len(nodes)
    # successors
    for i, nd in enumerate(nodes):
        k = nd.kind
        nx = [i + 1] if i + 1 < n else []
        tg = label_at.get
        if k == 'goto':
            t = tg(nd.target); nx = [t] if t is not None else []
            if t is None:
                nd.uses = ALLF
        elif k in ('cgoto', 'complex'):
            tl = []
            for x in (nd.target or []):
                t = tg(x)
                if t is None:
                    nd.uses = ALLF      # leaves the function
                else:
                    tl.append(t)
            nx = nx + tl
        elif k == 'br':
            if nd.target:
                t = tg(nd.target)
                if t is None:
                    nd.uses |= ALLF
                nx = nx + ([t] if t is not None else [])
        elif k == 'switch':
            tl = []
            for x in nd.target:
                t = tg(x)
                if t is None:
                    nd.uses = ALLF
                else:
                    tl.append(t)
            nx = tl
        elif k in ('ret', 'ptail'):
            nx = []
        nd.succ = nx
    # forward reaching definitions per CR field. State: tuple of 8 ints (bitmask of def ids; bit 0 = anything else).
    cmp_ids = {}
    for i, nd in enumerate(nodes):
        if nd.kind == 'cmp':
            cmp_ids[i] = len(cmp_ids) + 1
    reg_mask = {}       # gpr -> mask of fusable cmp ids using it
    for i, nd in enumerate(nodes):
        if nd.kind == 'cmp' and nd.A is not None:
            for r in nd.regs:
                reg_mask[r] = reg_mask.get(r, 0) | (1 << cmp_ids[i])
    all_op_mask = 0
    for v in reg_mask.values():
        all_op_mask |= v

    def kill_ops(st, mask):
        if not mask:
            return st
        out = None
        for f in range(8):
            if st[f] & mask:
                if out is None:
                    out = list(st)
                out[f] = (st[f] & ~mask) | 1
        return tuple(out) if out is not None else st

    def transfer(i, st):
        nd = nodes[i]
        k = nd.kind
        if k == 'cmp':
            l = list(st)
            l[nd.f] = (1 << cmp_ids[i]) if nd.A is not None else 1
            return tuple(l)
        if k == 'crother':
            if nd.exit_use:
                return tuple([1] * 8)
            m = 0
            for r in nd.writes:
                m |= reg_mask.get(r, 0)
            st = kill_ops(st, m)
            if nd.kills:
                l = list(st)
                for f in range(8):
                    if (nd.kills >> f) & 1:
                        l[f] = 1
                return tuple(l)
            return st
        if k == 'mfcr':
            m = 0
            for r in nd.writes:
                m |= reg_mask.get(r, 0)
            return kill_ops(st, m)
        if k in ('call', 'complex'):
            return kill_ops(st, all_op_mask)
        if k in ('plain', 'cgoto'):
            m = 0
            for r in nd.writes:
                m |= reg_mask.get(r, 0)
            if nd.regs == ('fpr',):
                pass
            return kill_ops(st, m)
        return st
    ENTRY = tuple([1] * 8)
    state = [None] * n
    if n:
        state[0] = ENTRY
    work = [0] if n else []
    inq = set(work)
    while work:
        i = work.pop()
        inq.discard(i)
        out = transfer(i, state[i])
        for sidx in nodes[i].succ:
            if state[sidx] is None:
                state[sidx] = out
            else:
                new = tuple(a | b for a, b in zip(state[sidx], out))
                if new == state[sidx]:
                    continue
                state[sidx] = new
            if sidx not in inq:
                inq.add(sidx)
                work.append(sidx)
    # fuse: a branch whose field has exactly one reaching def, a fusable compare, and bit != SO
    fused = {}          # br node index -> cmp node index
    for i, nd in enumerate(nodes):
        if nd.kind != 'br' or state[i] is None:
            continue
        s_ = state[i][nd.f]
        if s_ & 1 or s_ == 0 or (s_ & (s_ - 1)) != 0 or nd.bit == 0:
            continue
        cid = s_.bit_length() - 1
        ci = next((j for j, c in cmp_ids.items() if c == cid), None)
        if ci is None or nodes[ci].A is None:
            continue
        fused[i] = ci
    # liveness (backward), counting only the branches that stay unfused
    use = [0] * n
    kill = [0] * n
    for i, nd in enumerate(nodes):
        u = nd.uses
        if nd.kind == 'br':
            u = 0 if i in fused else (1 << nd.f)
            if not nd.target:
                u |= NONVOL          # `if (<cr bit>) return;`
            elif nd.target not in label_at:
                u |= ALLF            # a goto out of the function sees every field
        if i == n - 1 and nd.kind not in ('ret', 'ptail', 'goto', 'switch'):
            u |= NONVOL                  # falls off the end of the function: an implicit return
        use[i] = u
        kill[i] = nd.kills if nd.kind in ('cmp', 'crother', 'call') else 0
    live_in = [0] * n
    changed = True
    while changed:
        changed = False
        for i in range(n - 1, -1, -1):
            out = 0
            for sidx in nodes[i].succ:
                out |= live_in[sidx]
            v = use[i] | (out & ~kill[i])
            if v != live_in[i]:
                live_in[i] = v
                changed = True
    live_out = [0] * n
    for i in range(n):
        o = 0
        for sidx in nodes[i].succ:
            o |= live_in[sidx]
        live_out[i] = o
    new = list(lines)
    drop = set()
    for bi, ci in fused.items():
        b, c = nodes[bi], nodes[ci]
        op = {3: '<', 2: '>', 1: '=='}[b.bit]
        cond = '((%s)(%s) %s (%s)(%s))' % (c.T, c.A, op, c.T, c.B)
        l = lines[b.line]
        m = re.search(r'\(\(ctx->cr >> \d+\) & 1\)', l)
        new[b.line] = l[:m.start()] + cond + l[m.end():]
    for ci, c in ((i, nd) for i, nd in enumerate(nodes) if nd.kind == 'cmp'):
        if c.A is not None and not (live_out[ci] >> c.f) & 1:
            drop.add(c.line)
    if not fused and not drop:
        return lines
    return [l for i, l in enumerate(new) if i not in drop]


def opt_function_lines(lines, passes, exposed):
    if 'cs' in passes:
        lines = opt_cs(lines)
    if 'cr' in passes:
        lines = opt_cr(lines, exposed)
    if 'tail' in passes:
        lines = opt_tail(lines)
    return lines


# What a function with a __restrict context may call without handing the context on: helpers that never look at it.
# Everything else (ppu_stwcx32, ppu_stdcx64, setjmp, the hooks of project/) keeps the function out of the pass.
NOALIAS_CALL_RE = re.compile(r'\b([A-Za-z_]\w*)\s*\(')
NOALIAS_PURE_RE = re.compile(r'(?:if|for|while|switch|return|sizeof|defined|memcpy|memset|sqrt|fabs|fma|trunc|nearbyint|floor|ceil|'
                             r'vm_(?:read|write)\w+|vm_raw_\w+|VM_RAW_\w+|vmx_\w+|ppc_\w+|ppu_f\w+|ppu_v\w+|ppu_timebase_now|'
                             r'ppu_mtfs\w+|ppu_mcrfs|PPU_FENCE|DRAIN_TRAMPOLINE|PPU_TAIL|PPU_MM_SNAP|cntlzw|_*BitScan\w+|_*u?mul128|'
                             r'ds_phys_hint|ds_phys_ahead_\w+|'     # project/ds_phys_native.cpp, fix 477: they get numbers, never the context
                             r'__builtin_(?:clz|clzll|expect|bswap\w+|fma\w*|sqrt\w*|trunc|rint|nearbyint)|_mm_\w+|'
                             r'(?:u?int(?:8|16|32|64)_t|double|float|int|void))$')


def noalias_ok(lines):
    """True when nothing the function calls can reach its context except through ctx."""
    for l in lines:
        if 'reserve_addr' in l:
            return False
        for m in NOALIAS_CALL_RE.finditer(l):
            if NOALIAS_PURE_RE.match(m.group(1)) or re.match(r'(?:ctx\b|\w+,\s*ctx\))', l[m.end():]):
                continue
            return False
    return True


def opt_body(text, passes, exposed):
    """Apply the per-function passes to every function of a chunk's text."""
    out = []
    cur = None
    buf = []
    for l in text.split('\n'):
        if cur is None:
            out.append(l)
            if FDEF_RE.match(l.replace('__restrict ', '')):
                cur = l
                buf = []
        elif l == '}':
            if 'noalias' in passes and noalias_ok(buf):
                out[-1] = out[-1].replace('(ppu_context* ctx) {', '(ppu_context* __restrict ctx) {')
            out.extend(opt_function_lines(buf, passes, exposed))
            out.append(l)
            cur = None
        else:
            buf.append(l)
    if cur is not None:
        out.extend(buf)
    return '\n'.join(out)


# --- the functions that read a volatile CR field before writing it ------------------------------
def find_exposed(text):
    """Names of functions that can read CR0/1/5/6/7 as left by their caller. Anything unclassifiable counts."""
    res = set()
    cur = None
    buf = []
    for l in text.split('\n'):
        if cur is None:
            m = FDEF_RE.match(l)
            if m:
                cur = m.group(1)
                buf = []
        elif l == '}':
            if any('ctx->cr' in b and 'cr_val' not in b for b in buf):
                if _entry_exposed(buf):
                    res.add(cur)
            cur = None
        else:
            buf.append(l)
    return res


def _entry_exposed(lines):
    # cheap and conservative: a CR read (branch test, mfcr, crother use) that is reachable from entry before any
    # compare writes that field in straight-line order of the text; good enough to flag the rare functions.
    written = 0
    for l in lines:
        s = l.strip()
        if CMP_RE.match(s) or FCMP_RE.match(s):
            m = re.search(r'ctx->cr & ~\(0xFu << (\d+)\)', s)
            if m:
                written |= 1 << ((28 - int(m.group(1))) // 4)
            continue
        m = BR_RE.match(s) or BR_RE2.match(s)
        if m:
            k = int(m.group(2)) if m.re is BR_RE else int(m.group(1))
            f = (31 - k) // 4
            if not (written >> f) & 1 and (VOLATILE >> f) & 1:
                return True
            continue
        if 'ctx->cr' in s:
            kills, uses, _w = _cr_other(s)
            if (uses & VOLATILE & ~written):
                return True
            written |= kills
    return False



RAW_ANCHOR = '#define vm_write64(a, v) vm_write64_mm(&_mm, a, v)\n#endif\n'
RAW_MACROS = '#define vm_raw_ld16(d, e) vm_raw_ld16_mm(&_mm, d, e)\n#define vm_raw_st16(e, s) vm_raw_st16_mm(&_mm, e, s)\n'
SO_TERM = ' | ((ctx->xer >> 31) & 1u)'


# ---------------------------------------------------------------------------------------------
# vscr / vbyte / nan (NOTES fix 240)
# ---------------------------------------------------------------------------------------------

VSCR_ARG = ', ctx->vscr)'
VSCR_WRITE_RE = re.compile(r'ctx->vscr\s*=[^=]')
VMX_ANCHOR = '#include "ppu_vmx.h"'

VBYTE_HELPERS = r"""
/* tools/lift_opt.py vbyte: the lifter's VMX byte loops as helpers (NOTES fix 240). */
#ifndef LIFT_OPT_VBYTE
#define LIFT_OPT_VBYTE 1
#if defined(__aarch64__) && !defined(PPU_NO_NEON_VBYTE)
#include <arm_neon.h>
#define LO_VB static inline __attribute__((always_inline))
LO_VB uint8x16_t lo_iota16(void) { const uint8x16_t i = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15}; return i; }
LO_VB void ppu_vperm_x(void* d, const void* a, const void* b, const void* c) {
    uint8x16x2_t t; t.val[0] = vld1q_u8((const uint8_t*)a); t.val[1] = vld1q_u8((const uint8_t*)b);
    vst1q_u8((uint8_t*)d, vqtbl2q_u8(t, vandq_u8(vld1q_u8((const uint8_t*)c), vdupq_n_u8(0x1F)))); }
LO_VB void ppu_lvlx_x(void* d, uint64_t ea) {
    const uint8x16_t v = vld1q_u8(vm_base + (uint32_t)(ea & ~0xFULL));
    vst1q_u8((uint8_t*)d, vqtbl1q_u8(v, vaddq_u8(lo_iota16(), vdupq_n_u8((uint8_t)(ea & 0xF))))); }
LO_VB void ppu_lvrx_x(void* d, uint64_t ea) {
    if (!(ea & 0xF)) { vst1q_u8((uint8_t*)d, vdupq_n_u8(0)); return; }   /* loads nothing, as the loop */
    const uint8x16_t v = vld1q_u8(vm_base + (uint32_t)(ea & ~0xFULL));
    vst1q_u8((uint8_t*)d, vqtbl1q_u8(v, vaddq_u8(lo_iota16(), vdupq_n_u8((uint8_t)((ea & 0xF) - 16))))); }
LO_VB void ppu_lvsl_x(void* d, uint8_t b) { vst1q_u8((uint8_t*)d, vaddq_u8(lo_iota16(), vdupq_n_u8(b))); }
LO_VB void ppu_vadduwm_x(void* d, const void* a, const void* b) {
    const uint32x4_t x = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8((const uint8_t*)a)));
    const uint32x4_t y = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8((const uint8_t*)b)));
    vst1q_u8((uint8_t*)d, vrev32q_u8(vreinterpretq_u8_u32(vaddq_u32(x, y)))); }
LO_VB void ppu_vadduhm_x(void* d, const void* a, const void* b) {
    const uint16x8_t x = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8((const uint8_t*)a)));
    const uint16x8_t y = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8((const uint8_t*)b)));
    vst1q_u8((uint8_t*)d, vrev16q_u8(vreinterpretq_u8_u16(vaddq_u16(x, y)))); }
#elif defined(PPU_VSSE) && defined(__SSSE3__)
/* 0x70 added to an index of 0 to 31: from 16 on it has the top bit, for which pshufb gives 0 */
#define LO_VB static inline __attribute__((always_inline))
LO_VB __m128i lo_ld(const void* p) { return _mm_loadu_si128((const __m128i*)p); }
LO_VB void lo_st(void* p, __m128i v) { _mm_storeu_si128((__m128i*)p, v); }
LO_VB __m128i lo_iota16(void) { return _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15); }
LO_VB void ppu_vperm_x(void* d, const void* a, const void* b, const void* c) {
    const __m128i x = _mm_and_si128(lo_ld(c), _mm_set1_epi8(0x1F)), k = _mm_set1_epi8(0x70);
    lo_st(d, _mm_or_si128(_mm_shuffle_epi8(lo_ld(a), _mm_add_epi8(x, k)),
                          _mm_shuffle_epi8(lo_ld(b), _mm_add_epi8(_mm_xor_si128(x, _mm_set1_epi8(0x10)), k)))); }
LO_VB void ppu_lvlx_x(void* d, uint64_t ea) {
    const __m128i v = _mm_load_si128((const __m128i*)(vm_base + (uint32_t)(ea & ~0xFULL)));
    lo_st(d, _mm_shuffle_epi8(v, _mm_add_epi8(lo_iota16(), _mm_set1_epi8((char)(0x70 + (ea & 0xF)))))); }
LO_VB void ppu_lvrx_x(void* d, uint64_t ea) {
    if (!(ea & 0xF)) { lo_st(d, _mm_setzero_si128()); return; }   /* loads nothing, as the loop */
    const __m128i v = _mm_load_si128((const __m128i*)(vm_base + (uint32_t)(ea & ~0xFULL)));
    lo_st(d, _mm_shuffle_epi8(v, _mm_add_epi8(lo_iota16(), _mm_set1_epi8((char)((int)(ea & 0xF) - 16))))); }
LO_VB void ppu_lvsl_x(void* d, uint8_t b) { lo_st(d, _mm_add_epi8(lo_iota16(), _mm_set1_epi8((char)b))); }
LO_VB __m128i lo_rev4(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)); }
LO_VB __m128i lo_rev2(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14)); }
LO_VB void ppu_vadduwm_x(void* d, const void* a, const void* b) { lo_st(d, lo_rev4(_mm_add_epi32(lo_rev4(lo_ld(a)), lo_rev4(lo_ld(b))))); }
LO_VB void ppu_vadduhm_x(void* d, const void* a, const void* b) { lo_st(d, lo_rev2(_mm_add_epi16(lo_rev2(lo_ld(a)), lo_rev2(lo_ld(b))))); }
#else
#define LO_VB static inline
LO_VB void ppu_vperm_x(void* d_, const void* a_, const void* b_, const void* c_) {
    const uint8_t* a = (const uint8_t*)a_; const uint8_t* b = (const uint8_t*)b_; const uint8_t* c = (const uint8_t*)c_;
    uint8_t tmp[16]; for (int i = 0; i < 16; i++) { uint8_t sel = c[i] & 0x1F; tmp[i] = (sel < 16) ? a[sel] : b[sel - 16]; }
    memcpy(d_, tmp, 16); }
LO_VB void ppu_lvlx_x(void* d_, uint64_t ea) {
    uint32_t sh = (uint32_t)(ea & 0xF); uint8_t* m = vm_base + (uint32_t)(ea & ~0xFULL); uint8_t* d = (uint8_t*)d_;
    for (int i = 0; i < 16; i++) d[i] = (sh + (uint32_t)i < 16) ? m[sh + i] : 0; }
LO_VB void ppu_lvrx_x(void* d_, uint64_t ea) {
    uint32_t sh = (uint32_t)(ea & 0xF); uint8_t* m = vm_base + (uint32_t)(ea & ~0xFULL); uint8_t* d = (uint8_t*)d_;
    for (int i = 0; i < 16; i++) d[i] = ((uint32_t)i >= 16u - sh) ? m[i - (int)(16u - sh)] : 0; }
LO_VB void ppu_lvsl_x(void* d, uint8_t b) { for (int i = 0; i < 16; i++) ((uint8_t*)d)[i] = (uint8_t)(b + i); }
LO_VB void ppu_vadduwm_x(void* d_, const void* a_, const void* b_) {
    const uint8_t* a = (const uint8_t*)a_; const uint8_t* b = (const uint8_t*)b_; uint8_t d[16];
    for (int i = 0; i < 4; i++) { uint32_t x = 0, y = 0; for (int k = 0; k < 4; k++) { x = (x << 8) | a[i*4+k]; y = (y << 8) | b[i*4+k]; }
        uint32_t r = x + y; for (int k = 0; k < 4; k++) d[i*4+k] = (uint8_t)(r >> (8 * (3 - k))); }
    memcpy(d_, d, 16); }
LO_VB void ppu_vadduhm_x(void* d_, const void* a_, const void* b_) {
    const uint8_t* a = (const uint8_t*)a_; const uint8_t* b = (const uint8_t*)b_; uint8_t d[16];
    for (int i = 0; i < 8; i++) { uint16_t x = (uint16_t)(a[i*2] << 8 | a[i*2+1]), y = (uint16_t)(b[i*2] << 8 | b[i*2+1]);
        uint16_t r = (uint16_t)(x + y); d[i*2] = (uint8_t)(r >> 8); d[i*2+1] = (uint8_t)r; }
    memcpy(d_, d, 16); }
#endif
#undef LO_VB
#endif
"""

_VR = r'&ctx->vr\[(\d+)\]'
VBYTE_RES = [
    (re.compile(r'\{ uint8_t\* a = \(uint8_t\*\)' + _VR + r'; uint8_t\* b = \(uint8_t\*\)' + _VR + r'; uint8_t\* c = \(uint8_t\*\)' + _VR
                + r'; uint8_t\* d = \(uint8_t\*\)' + _VR + r'; uint8_t tmp\[16\]; for \(int i = 0; i < 16; i\+\+\) \{ uint8_t sel = c\[i\] & 0x1F; '
                r'tmp\[i\] = \(sel < 16\) \? a\[sel\] : b\[sel - 16\]; \} memcpy\(d, tmp, 16\); \}'),
     r'ppu_vperm_x(&ctx->vr[\4], &ctx->vr[\1], &ctx->vr[\2], &ctx->vr[\3]);'),
    (re.compile(r'\{ uint64_t ea = ([^;]+); uint32_t sh = \(uint32_t\)\(ea & 0xF\); uint8_t\* m = vm_base \+ \(uint32_t\)\(ea & ~0xFULL\); '
                r'uint8_t\* d = \(uint8_t\*\)' + _VR + r'; for \(int i = 0; i < 16; i\+\+\) d\[i\] = \(sh \+ \(uint32_t\)i < 16\) \? m\[sh \+ i\] : 0; \}'),
     r'ppu_lvlx_x(&ctx->vr[\2], \1);'),
    (re.compile(r'\{ uint64_t ea = ([^;]+); uint32_t sh = \(uint32_t\)\(ea & 0xF\); uint8_t\* m = vm_base \+ \(uint32_t\)\(ea & ~0xFULL\); '
                r'uint8_t\* d = \(uint8_t\*\)' + _VR + r'; for \(int i = 0; i < 16; i\+\+\) d\[i\] = \(\(uint32_t\)i >= 16u - sh\) \? '
                r'm\[i - \(int\)\(16u - sh\)\] : 0; \}'),
     r'ppu_lvrx_x(&ctx->vr[\2], \1);'),
    (re.compile(r'\{ uint8_t b = \(uint8_t\)(\(\(ctx->gpr\[\d+\]\) & 0xF\)); for \(int i = 0; i < 16; i\+\+\) \(\(uint8_t\*\)' + _VR + r'\)\[i\] = b \+ i; \}'),
     r'ppu_lvsl_x(&ctx->vr[\2], (uint8_t)\1);'),
    (re.compile(r'\{ const uint8_t\* a=\(const uint8_t\*\)' + _VR + r'; const uint8_t\* b=\(const uint8_t\*\)' + _VR + r'; uint8_t d\[16\]; '
                r'for\(int i=0;i<4;i\+\+\)\{ uint32_t x=0,y=0; for\(int k=0;k<4;k\+\+\)\{ x=\(uint32_t\)\(\(x<<8\)\|a\[i\*4\+k\]\); '
                r'y=\(uint32_t\)\(\(y<<8\)\|b\[i\*4\+k\]\); \} uint32_t r=\(uint32_t\)\(x\+y\); for\(int k=0;k<4;k\+\+\) '
                r'd\[i\*4\+k\]=\(uint8_t\)\(r>>\(8\*\(4-1-k\)\)\); \} memcpy\(' + _VR + r', d, 16\); \}'),
     r'ppu_vadduwm_x(&ctx->vr[\3], &ctx->vr[\1], &ctx->vr[\2]);'),
    (re.compile(r'\{ const uint8_t\* a=\(const uint8_t\*\)' + _VR + r'; const uint8_t\* b=\(const uint8_t\*\)' + _VR + r'; uint8_t d\[16\]; '
                r'for\(int i=0;i<8;i\+\+\)\{ uint16_t x=0,y=0; for\(int k=0;k<2;k\+\+\)\{ x=\(uint16_t\)\(\(x<<8\)\|a\[i\*2\+k\]\); '
                r'y=\(uint16_t\)\(\(y<<8\)\|b\[i\*2\+k\]\); \} uint16_t r=\(uint16_t\)\(x\+y\); for\(int k=0;k<2;k\+\+\) '
                r'd\[i\*2\+k\]=\(uint8_t\)\(r>>\(8\*\(2-1-k\)\)\); \} memcpy\(' + _VR + r', d, 16\); \}'),
     r'ppu_vadduhm_x(&ctx->vr[\3], &ctx->vr[\1], &ctx->vr[\2]);'),
]

# vsse (NOTES fix 390). The macros keep the lifter's own statement for builds without SSSE3. d may be a or b: every form reads first.
VSSE_HELPERS = r"""
/* tools/lift_opt.py vsse: vector moves, logic, splats, shifts and merges as one instruction each (NOTES fix 390). */
#ifndef LIFT_OPT_VSSE
#define LIFT_OPT_VSSE 1
#if defined(PPU_VSSE) && defined(__SSSE3__)
#define VX_L(p) _mm_loadu_si128((const __m128i*)(p))
#define VX_S(p, v) _mm_storeu_si128((__m128i*)(p), v)
#define VX_SPLTW(d, a, n) VX_S(d, _mm_shuffle_epi32(VX_L(a), (n) * 0x55))
#define VX_SLDOI(d, a, b, n) VX_S(d, _mm_alignr_epi8(VX_L(b), VX_L(a), n))
#define VX_SEL(d, a, b, c) do { const __m128i _c = VX_L(c); VX_S(d, _mm_or_si128(_mm_andnot_si128(_c, VX_L(a)), _mm_and_si128(VX_L(b), _c))); } while (0)
#define VX_XOR(d, a, b) VX_S(d, _mm_xor_si128(VX_L(a), VX_L(b)))
#define VX_OR(d, a, b) VX_S(d, _mm_or_si128(VX_L(a), VX_L(b)))
#define VX_AND(d, a, b) VX_S(d, _mm_and_si128(VX_L(a), VX_L(b)))
#define VX_ANDC(d, a, b) VX_S(d, _mm_andnot_si128(VX_L(b), VX_L(a)))
#define VX_NOR(d, a, b) VX_S(d, _mm_xor_si128(_mm_or_si128(VX_L(a), VX_L(b)), _mm_set1_epi32(-1)))
#define VX_MRGHW(d, a, b) VX_S(d, _mm_unpacklo_epi32(VX_L(a), VX_L(b)))
#define VX_MRGLW(d, a, b) VX_S(d, _mm_unpackhi_epi32(VX_L(a), VX_L(b)))
#define VX_SPLTISW(d, n) VX_S(d, _mm_set1_epi32((int)__builtin_bswap32((uint32_t)(int32_t)(n))))
#elif defined(PPU_VSSE) && defined(__aarch64__)   /* NOTES fix 446 */
#define VX_L(p) vld1q_u8((const uint8_t*)(p))
#define VX_L4(p) vreinterpretq_u32_u8(VX_L(p))
#define VX_S(p, v) vst1q_u8((uint8_t*)(p), v)
#define VX_S4(p, v) VX_S(p, vreinterpretq_u8_u32(v))
#define VX_SPLTW(d, a, n) VX_S4(d, vdupq_laneq_u32(VX_L4(a), n))
#define VX_SLDOI(d, a, b, n) VX_S(d, vextq_u8(VX_L(a), VX_L(b), n))
#define VX_SEL(d, a, b, c) VX_S(d, vbslq_u8(VX_L(c), VX_L(b), VX_L(a)))
#define VX_XOR(d, a, b) VX_S(d, veorq_u8(VX_L(a), VX_L(b)))
#define VX_OR(d, a, b) VX_S(d, vorrq_u8(VX_L(a), VX_L(b)))
#define VX_AND(d, a, b) VX_S(d, vandq_u8(VX_L(a), VX_L(b)))
#define VX_ANDC(d, a, b) VX_S(d, vbicq_u8(VX_L(a), VX_L(b)))
#define VX_NOR(d, a, b) VX_S(d, vmvnq_u8(vorrq_u8(VX_L(a), VX_L(b))))
#define VX_MRGHW(d, a, b) VX_S4(d, vzip1q_u32(VX_L4(a), VX_L4(b)))
#define VX_MRGLW(d, a, b) VX_S4(d, vzip2q_u32(VX_L4(a), VX_L4(b)))
#define VX_SPLTISW(d, n) VX_S4(d, vdupq_n_u32(__builtin_bswap32((uint32_t)(int32_t)(n))))
#else
#define VX_2(d_, e0, e1) do { const uint64_t _0 = e0, _1 = e1; ((uint64_t*)(d_))[0] = _0; ((uint64_t*)(d_))[1] = _1; } while (0)
#define VX_Q(p, i) (((const uint64_t*)(p))[i])
#define VX_SPLTW(d_, a, n) do { uint32_t* d = (uint32_t*)(d_); const uint32_t val = ((const uint32_t*)(a))[n]; d[0] = d[1] = d[2] = d[3] = val; } while (0)
#define VX_SLDOI(d, a, b, n) do { uint8_t tmp[32]; memcpy(tmp, a, 16); memcpy(tmp + 16, b, 16); memcpy(d, tmp + (n), 16); } while (0)
#define VX_SEL(d, a, b, c) VX_2(d, (VX_Q(a, 0) & ~VX_Q(c, 0)) | (VX_Q(b, 0) & VX_Q(c, 0)), (VX_Q(a, 1) & ~VX_Q(c, 1)) | (VX_Q(b, 1) & VX_Q(c, 1)))
#define VX_XOR(d, a, b) VX_2(d, VX_Q(a, 0) ^ VX_Q(b, 0), VX_Q(a, 1) ^ VX_Q(b, 1))
#define VX_OR(d, a, b) VX_2(d, VX_Q(a, 0) | VX_Q(b, 0), VX_Q(a, 1) | VX_Q(b, 1))
#define VX_AND(d, a, b) VX_2(d, VX_Q(a, 0) & VX_Q(b, 0), VX_Q(a, 1) & VX_Q(b, 1))
#define VX_ANDC(d, a, b) VX_2(d, VX_Q(a, 0) & ~VX_Q(b, 0), VX_Q(a, 1) & ~VX_Q(b, 1))
#define VX_NOR(d, a, b) VX_2(d, ~(VX_Q(a, 0) | VX_Q(b, 0)), ~(VX_Q(a, 1) | VX_Q(b, 1)))
#define VX_W(p, i) (((const uint32_t*)(p))[i])
#define VX_MRGHW(d, a, b) do { const uint32_t t[4] = { VX_W(a, 0), VX_W(b, 0), VX_W(a, 1), VX_W(b, 1) }; memcpy(d, t, 16); } while (0)
#define VX_MRGLW(d, a, b) do { const uint32_t t[4] = { VX_W(a, 2), VX_W(b, 2), VX_W(a, 3), VX_W(b, 3) }; memcpy(d, t, 16); } while (0)
#define VX_SPLTISW(d, n) do { uint32_t v[4]; for (int i = 0; i < 4; i++) v[i] = (uint32_t)(int32_t)(n); ppu_vstu4(d, v); } while (0)
#endif
#endif
"""
_VQ = re.escape('{ uint64_t* d = (uint64_t*)') + _VR + re.escape('; uint64_t* a = (uint64_t*)') + _VR + re.escape('; uint64_t* b = (uint64_t*)') + _VR
_VN = re.escape('{ uint64_t* d=(uint64_t*)') + _VR + re.escape('; uint64_t* a=(uint64_t*)') + _VR + re.escape('; uint64_t* b=(uint64_t*)') + _VR
_VM = re.escape('{ uint32_t* d=(uint32_t*)') + _VR + re.escape('; uint32_t* a=(uint32_t*)') + _VR + re.escape('; uint32_t* b=(uint32_t*)') + _VR
_DAB = r'(&ctx->vr[\1], &ctx->vr[\2], &ctx->vr[\3]);'
VSSE_RES = [
    (re.compile(re.escape('{ uint32_t* d = (uint32_t*)') + _VR + re.escape('; uint32_t val = ((uint32_t*)') + _VR + r'\)\[([0-3])\]; d\[0\] = d\[1\] = d\[2\] = d\[3\] = val; \}'),
     r'VX_SPLTW(&ctx->vr[\1], &ctx->vr[\2], \3);'),
    (re.compile(re.escape('{ uint8_t tmp[32]; memcpy(tmp, ') + _VR + re.escape(', 16); memcpy(tmp+16, ') + _VR + re.escape(', 16); memcpy(') + _VR + r', tmp \+ (\d+), 16\); \}'),
     r'VX_SLDOI(&ctx->vr[\3], &ctx->vr[\1], &ctx->vr[\2], \4);'),
    (re.compile(_VN + re.escape('; uint64_t* c=(uint64_t*)') + _VR + re.escape('; d[0]=(a[0]&~c[0])|(b[0]&c[0]); d[1]=(a[1]&~c[1])|(b[1]&c[1]); }')),
     r'VX_SEL(&ctx->vr[\1], &ctx->vr[\2], &ctx->vr[\3], &ctx->vr[\4]);'),
    (re.compile(_VQ + re.escape('; d[0] = a[0] ^ b[0]; d[1] = a[1] ^ b[1]; }')), 'VX_XOR' + _DAB),
    (re.compile(_VQ + re.escape('; d[0] = a[0] | b[0]; d[1] = a[1] | b[1]; }')), 'VX_OR' + _DAB),
    (re.compile(_VN + re.escape('; for(int i=0;i<2;i++) d[i]=a[i]&b[i]; }')), 'VX_AND' + _DAB),
    (re.compile(_VN + re.escape('; d[0]=a[0]&~b[0]; d[1]=a[1]&~b[1]; }')), 'VX_ANDC' + _DAB),
    (re.compile(_VN + re.escape('; d[0]=~(a[0]|b[0]); d[1]=~(a[1]|b[1]); }')), 'VX_NOR' + _DAB),
    (re.compile(_VM + re.escape('; uint32_t t[4]; t[0]=a[0]; t[1]=b[0]; t[2]=a[1]; t[3]=b[1]; memcpy(d, t, 16); }')), 'VX_MRGHW' + _DAB),
    (re.compile(_VM + re.escape('; uint32_t t[4]; t[0]=a[2]; t[1]=b[2]; t[2]=a[3]; t[3]=b[3]; memcpy(d, t, 16); }')), 'VX_MRGLW' + _DAB),
    (re.compile(re.escape('{ uint32_t v[4]; for(int i=0;i<4;i++) v[i]=(uint32_t)(int32_t)') + r'(-?\d+); ppu_vstu4\(' + _VR + r',v\); \}'),
     r'VX_SPLTISW(&ctx->vr[\2], \1);'),
]
VSSE_DEF = """/* tools/lift_opt.py vsse (NOTES fix 390) */
#ifndef PPU_VSSE
#define PPU_VSSE 1
#endif
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif
"""

NAN_BIN_OLD = '''static inline double ppu_fp_bin(double a, double b, double r)
{
    if (a != a) return ppu_fp_quiet(a);
    if (b != b) return ppu_fp_quiet(b);
    if (r != r) return ppu_fp_default_qnan();
    return r;
}'''
NAN_BIN_NEW = '''static inline double ppu_fp_bin(double a, double b, double r)
{
    if (__builtin_expect(r == r, 1)) return r;   /* lift_opt nan: a NaN operand always gives a NaN result */
    if (a != a) return ppu_fp_quiet(a);
    if (b != b) return ppu_fp_quiet(b);
    return ppu_fp_default_qnan();
}'''
NAN_FMA_OLD = '''    if (a != a) return ppu_fp_quiet(a);
    if (b != b) return ppu_fp_quiet(b);
    if (c != c) return ppu_fp_quiet(c);
    double r = fma(a, c, neg_b ? -b : b);
    if (r != r) return ppu_fp_default_qnan();
#else'''
NAN_FMA_NEW = '''    double r = fma(a, c, neg_b ? -b : b);
    if (__builtin_expect(r != r, 0)) {   /* lift_opt nan: only then do the operands matter */
        if (a != a) return ppu_fp_quiet(a);
        if (b != b) return ppu_fp_quiet(b);
        if (c != c) return ppu_fp_quiet(c);
        return ppu_fp_default_qnan();
    }
#else'''


def vscr_written(text):
    return VSCR_WRITE_RE.search(text) is not None


def opt_vscr(text):
    return text.replace(VSCR_ARG, ', 0u)') if VSCR_ARG in text else text


def opt_vbyte(text):
    n = 0
    for rx, rep in VBYTE_RES:
        text, k = rx.subn(rep, text)
        n += k
    if n:
        if VMX_ANCHOR not in text:
            raise SystemExit('lift_opt: vbyte: no %s line to put the helpers after' % VMX_ANCHOR)
        i = text.index('\n', text.index(VMX_ANCHOR)) + 1
        text = text[:i] + VBYTE_HELPERS + text[i:]
    return text


def opt_vsse(text):
    n = 0
    for rx, rep in VSSE_RES:
        text, k = rx.subn(rep, text)
        n += k
    if n:
        if VMX_ANCHOR not in text:
            raise SystemExit('lift_opt: vsse: no %s line to put the helpers after' % VMX_ANCHOR)
        i = text.index('\n', text.index(VMX_ANCHOR)) + 1
        text = text[:i] + VSSE_HELPERS + text[i:]
    return text


def opt_nan(text):
    if NAN_BIN_OLD in text:
        text = text.replace(NAN_BIN_OLD, NAN_BIN_NEW, 1)
    if NAN_FMA_OLD in text:
        text = text.replace(NAN_FMA_OLD, NAN_FMA_NEW, 1)
    return text


def opt_chunk(text, passes, exposed=frozenset()):
    if 'drain' in passes:
        m = DRAIN_RE.search(text)
        if m is None:
            if 'DRAIN_TRAMPOLINE' in text:
                raise SystemExit('lift_opt: DRAIN_TRAMPOLINE macro has an unexpected shape')
        else:
            toc = m.group('toc') or ''
            text = text[:m.start()] + DRAIN_NEW % toc + text[m.end():]
    if 'mem' in passes and RAW_ANCHOR in text and RAW_MACROS not in text:
        text = text.replace(RAW_ANCHOR, RAW_ANCHOR + RAW_MACROS, 1)
    if 'so' in passes and SO_TERM in text:
        text = text.replace(SO_TERM, '')
    if 'cs' in passes or 'cr' in passes or 'noalias' in passes or 'tail' in passes:
        text = opt_body(text, passes, exposed)
    if 'vscr' in passes:
        text = opt_vscr(text)
    if 'vbyte' in passes or 'vsse' in passes:
        text = opt_vbyte(text)
    if 'vsse' in passes:
        text = opt_vsse(text)
    if 'nan' in passes:
        text = opt_nan(text)
    if 'tail' in passes and 'PPU_TAIL' in text:
        # after DRAIN_NEW's #endif (the drain pass has run: main() makes tail need it)
        k = text.find(DRAIN_NEW_TAIL_ANCHOR)
        if k < 0:
            raise SystemExit('lift_opt: tail: no DRAIN_TRAMPOLINE block to put PPU_TAIL after')
        k += len(DRAIN_NEW_TAIL_ANCHOR)
        text = text[:k] + TAIL_DEFS + text[k:]
    return text


def tail_writes(text):
    """(writes of g_trampoline_fn left, minus the PPU_TAIL fallback's own) for a chunk opt_chunk produced."""
    n = tail_left(text)
    return n - (1 if TAIL_DEFS in text else 0)


DRAIN_RT = '''/* Out-of-line half of DRAIN_TRAMPOLINE (tools/lift_opt.py). */
#include "ppu_recomp.h"
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
extern "C" void ppu_drain_slow(void* ctx)
{
    while (g_trampoline_fn) {
        void (*tf)(void*) = g_trampoline_fn;
        g_trampoline_fn = 0;
        tf(ctx);
    }
}
'''


def write_if_changed(path, data):
    if os.path.exists(path):
        with open(path, 'rb') as f:
            if f.read() == data:
                return False
    with open(path, 'wb') as f:
        f.write(data)
    return True


def is_chunk(name):
    return name.endswith(('.cpp', '.c')) and name.startswith('ppu_recomp_') and name != 'ppu_recomp_table.cpp'


def read_lifted(src):
    """The file as text with LF line ends: a tree lifted on Windows has CRLF (NOTES fix 240), which the
    passes' patterns do not expect. The copy is written with LF; the compiler does not mind."""
    with open(src, 'rb') as f:
        return f.read().decode('utf-8', errors='surrogateescape').replace('\r\n', '\n')


def exposed_of(src):
    return find_exposed(read_lifted(src))


def do_file(args):
    src, dst, passes, exposed = args
    left = 0
    text = read_lifted(src)
    name = os.path.basename(src)
    if name == 'ppu_recomp.h':
        if 'mem' in passes:
            text = opt_header(text)
        if 'vsse' in passes:
            text = VSSE_DEF + text
    elif is_chunk(name):
        text = opt_chunk(text, passes, exposed)
        if 'tail' in passes:
            left = tail_writes(text)
    return name, write_if_changed(os.path.join(dst, name), text.encode('utf-8', errors='surrogateescape')), left


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('src')
    ap.add_argument('dst')
    ap.add_argument('--passes', default=','.join(ALL_PASSES))
    ap.add_argument('-j', type=int, default=os.cpu_count() or 1)
    a = ap.parse_args()
    passes = set(p for p in a.passes.split(',') if p)
    bad = passes - set(ALL_PASSES)
    if bad:
        sys.exit('lift_opt: unknown pass %s' % ','.join(sorted(bad)))
    if 'tail' in passes and 'drain' not in passes:
        sys.exit('lift_opt: the tail pass needs the drain pass')
    os.makedirs(a.dst, exist_ok=True)
    files = sorted(glob.glob(os.path.join(a.src, '*')))
    files = [f for f in files if os.path.isfile(f)]
    exposed = frozenset()
    if 'vscr' in passes:
        w = [f for f in files if is_chunk(os.path.basename(f)) and vscr_written(read_lifted(f))]
        if w:
            passes.discard('vscr')
            print('lift_opt: vscr pass off, VSCR is written in %s' % ' '.join(os.path.basename(f) for f in w))
    # -j 1 runs in this process. On a Windows host CMake passes it: there the pool's spawned workers died at
    # start-up (OSError WinError 87 opening the parent, seen with Python 3.14) and the pool waited for them
    # for ever (NOTES fix 240).
    p = Pool(a.j) if a.j > 1 else None
    imap = p.imap_unordered if p else map
    try:
        if 'cr' in passes:
            ex = set()
            for r in imap(exposed_of, [f for f in files if is_chunk(os.path.basename(f))]):
                ex |= r
            exposed = frozenset(ex)
            print('lift_opt: %d functions read a volatile CR field first: %s'
                  % (len(exposed), ' '.join(sorted(exposed))))
        changed = 0
        left = {}
        for n, c, k in imap(do_file, [(f, a.dst, passes, exposed) for f in files]):
            changed += bool(c)
            if k:
                left[n] = k
    finally:
        if p:
            p.close()
            p.join()
    if 'drain' in passes:
        write_if_changed(os.path.join(a.dst, 'ppu_opt_rt.cpp'), DRAIN_RT.encode())
    if 'tail' in passes:
        if left:
            print('lift_opt: tail: DRAIN_TRAMPOLINE kept, g_trampoline_fn is still written in %s'
                  % ' '.join('%s (%d)' % kv for kv in sorted(left.items())))
        write_if_changed(os.path.join(a.dst, TAIL_HDR),
                         ('/* tools/lift_opt.py tail pass: 1 = no lifted chunk writes g_trampoline_fn. */\n'
                          '#define LIFT_OPT_TAIL_NODRAIN %d\n' % (0 if left else 1)).encode())
    keep = ({os.path.basename(f) for f in files} | ({'ppu_opt_rt.cpp'} if 'drain' in passes else set())
            | ({TAIL_HDR} if 'tail' in passes else set()))
    for n in os.listdir(a.dst):
        if n not in keep and n.endswith(('.c', '.cpp', '.h')):
            os.remove(os.path.join(a.dst, n))
    print('lift_opt: %d files, %d written (%s)' % (len(files), changed, ','.join(sorted(passes))))


if __name__ == '__main__':
    main()
