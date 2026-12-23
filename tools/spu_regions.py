#!/usr/bin/env python3
"""Loops of a lifted SPU image as C loops, with the SPU registers in C locals (NOTES fix 374).

The SPU lifter makes every basic block its own C function: registers are ctx->gpr[N] (memory, which every
local-store write may alias) and every step from block to block is a SPU_DIRECT tail call behind five checks. A
loop over several blocks therefore loads and stores its registers in every round. From the Dark Souls port's
tools/patch_lifted_regions.py; what is different here: it writes a copy (like tools/lift_opt.py, so port/spu stays
what the lifter and patches/lifted-code*.patch made), it takes the images by number, it refuses anything it cannot
read instead of only barriers, it can take long straight blocks too, a loop always reads the local store fresh in
every round, and it can write a compare build.

usage: spu_regions.py <spu_dir> <out_dir> [--images 6,7,8] [--blocks N] [--check]
  <spu_dir>    port/spu: folders spu_0006_at_<address>/ ... with spu_recomp.c and spu_recomp.h
  <out_dir>    gets <folder>/spu_recomp.c for each image; a file that would not change is left alone
  --images     image numbers (they are the same in every region of the game, the addresses are not)
  --blocks N   also turn blocks of N or more statements without a loop into regions (0 = none, the default)
  --check      the compare build (runtime/spu/spu_regions_rt.h says what it does)

What becomes a region:
  - a strongly connected set of blocks in the graph of SPU_DIRECT steps: every block of it that is entered from
    outside gets a body with all blocks of the set as labels, the registers loaded once at the entry;
  - a block that loops on itself (a goto to one of its own labels);
  - only the loop of such a block when there is something else than registers and local store around the loop.
Never inside a region: channels (so no DMA and no wait on one), calls, indirect branches, stops: a set of blocks
with one of them is left as lifted. The rules are SPU_DIRECT's own:
  - a step inside the region sets ctx->pc and is a goto only when SPU_DIRECT would have made its tail call;
    otherwise the registers are stored and the original SPU_DIRECT runs;
  - every way out stores the registers first and then runs as lifted.
The output includes spu_regions_rt.h and defines SPU_LS_NODIAG, SPU_LS_SSE and SPU_SHUFB_DIRECT for its file (see
spu_context.h and spu_helpers.h): the same bytes, but SPU_LS_WATCH and the other probes do not see its accesses.
"""
import argparse
import glob
import os
import re
import sys

MARK = '/* tools/spu_regions.py */'
FN_RE = re.compile(r'^void (\w+_spu_func_)([0-9A-F]+)\(spu_context\* ctx\) \{\s*$')
GPR_RE = re.compile(r'ctx->gpr\[(\d+)\]')
LS_CALL_RE = re.compile(r'\bspu_ls_(read128|write128)\(ctx,')
DIRECT_RE = re.compile(r'SPU_DIRECT\(ctx, (0x[0-9A-Fa-f]+), (\w+_spu_func_([0-9A-F]+))\);')
RET_RE = re.compile(r'\bSPU_RET\(ctx\);|\bSPU_RET_REG\(ctx, \d+\);')
COMMENT_LINE_RE = re.compile(r'/\*(?:(?!\*/).)*\*/;?')     # a line that is one comment and nothing else
LABEL_RE = re.compile(r'\bloc_([0-9A-F]+)\b')
GOTO_RE = re.compile(r'\bgoto (loc_[0-9A-F]+);')
GPR_USE_RE = re.compile(r'(&\s*)?ctx->gpr(\[(\d+)\])?((?:\.\w+)*)(\[\d+\])?')
WRITE_AFTER_RE = re.compile(r'\s*=(?!=)')
BAD_AFTER_RE = re.compile(r'\s*(?:[-+*/%&|^]=|<<=|>>=|\+\+|--)')


def parse(lines):
    """-> (name prefix, {pc: (first line, last line)}) of every lifted function."""
    funcs, prefix, cur = {}, None, None
    for i, ln in enumerate(lines):
        m = FN_RE.match(ln)
        if m:
            prefix, cur = m.group(1), m.group(2)
            funcs[cur] = [i, None]
        elif cur is not None and ln == '}':
            funcs[cur][1] = i
            cur = None
    return prefix, {k: tuple(v) for k, v in funcs.items() if v[1] is not None}


def body(lines, span):
    return [ln for ln in lines[span[0] + 1:span[1]] if ln.strip()]


def is_comment(ln):
    return COMMENT_LINE_RE.fullmatch(ln.strip()) is not None


def is_barrier(st):
    """Anything that uses ctx for something else than a register or a local-store quadword."""
    s = GPR_RE.sub('R', st)
    s = LS_CALL_RE.sub('LS(', s)
    s = DIRECT_RE.sub('D;', s)
    s = RET_RE.sub('RET;', s)
    return re.search(r'\bctx\b', s) is not None


def gpr_uses_ok(ln):
    """Every ctx->gpr use in ln is a plain read or a plain assignment to one register or one element of it:
    -> (read set, written set), or None for anything else (an address, a compound assignment, a whole array)."""
    rd, wr = set(), set()
    for m in GPR_USE_RE.finditer(ln):
        amp, idx, n, members, elem = m.groups()
        if amp or idx is None or (members and not elem) or members.count('.') > 1:
            return None
        before, after = ln[:m.start()].rstrip(), ln[m.end():]
        if before.endswith(('++', '--')) or re.search(r'&\s*\(*\s*$', before) or BAD_AFTER_RE.match(after):
            return None
        if WRITE_AFTER_RE.match(after):
            wr.add(int(n))
            if elem:
                rd.add(int(n))          # the other elements keep their value
        else:
            rd.add(int(n))
    return rd, wr


KNOWN_RE = re.compile(r'\b(?:if|goto|loc_[0-9A-F]+|D|RET|LS|R|uint(?:8|16|32|64)_t|int(?:8|16|32|64)_t|spu_[a-z0-9_]+|_u32|_s32|_u16|_s16|_u8|_s8'
                      r'|_u64|_s64|0x[0-9A-Fa-f]+u?|\d+u?)\b')


def plain(ln):
    """A statement of a kind this tool knows: register arithmetic by spu_* helpers, local-store quadwords, an if,
    a goto, SPU_DIRECT, SPU_RET. Everything else (a declaration, a return, a call of something) keeps the block
    out of every region."""
    st = ln.strip()
    if is_comment(st) or re.fullmatch(r'loc_[0-9A-F]+:', st):
        return True
    if is_barrier(ln) or gpr_uses_ok(ln) is None:
        return False
    s = RET_RE.sub('RET;', DIRECT_RE.sub('D;', LS_CALL_RE.sub('LS(', GPR_RE.sub('R', re.sub(r'/\*.*?\*/', '', st)))))
    if re.search(r'\bspu_(?:halt|stop|wrch|rdch|rchcnt|indirect_branch|drain|arch_fence|wait|getllar)\w*', s):
        return False
    return re.sub(r'[\s.,;:(){}\[\]=<>!&|^~+\-*/%?]', '', KNOWN_RE.sub('', s)) == ''


def balanced(code):
    d = 0
    for ln in code:
        for ch in re.sub(r'/\*.*?\*/', '', ln):
            d += (ch == '{') - (ch == '}')
            if d < 0:
                return False
    return d == 0


def sccs(nodes, edges):
    """Strongly connected sets (Tarjan, with a stack of its own: some images have long chains)."""
    idx, low, on, st, out, n = {}, {}, set(), [], [], 0
    for root in nodes:
        if root in idx:
            continue
        work = [(root, iter(edges.get(root, ())))]
        idx[root] = low[root] = n; n += 1; st.append(root); on.add(root)
        while work:
            v, it = work[-1]
            for w in it:
                if w not in nodes:
                    continue
                if w not in idx:
                    idx[w] = low[w] = n; n += 1; st.append(w); on.add(w)
                    work.append((w, iter(edges.get(w, ()))))
                    break
                if w in on:
                    low[v] = min(low[v], idx[w])
            else:
                work.pop()
                if work:
                    low[work[-1][0]] = min(low[work[-1][0]], low[v])
                if low[v] == idx[v]:
                    comp = []
                    while True:
                        w = st.pop(); on.discard(w); comp.append(w)
                        if w == v:
                            break
                    out.append(comp)
    return out


def regs_of(code):
    rd, wr = set(), set()
    for ln in code:
        if not is_comment(ln):
            r, w = gpr_uses_ok(ln)
            rd |= r; wr |= w
    return sorted(rd | wr), sorted(wr)


def locals_of(st):
    st = GPR_RE.sub(lambda m: 'r' + m.group(1), st)
    st = st.replace('spu_ls_read128(ctx, ', 'spu_ls_read128_b(ctx, rg_ls, ')
    return st.replace('spu_ls_write128(ctx, ', 'spu_ls_write128_b(ctx, rg_ls, ')


def store(wr):
    return ' '.join('ctx->gpr[%d] = r%d;' % (n, n) for n in wr)


def region(entry, comp, bodies):
    """The body of the function of `entry` with the whole set `comp` in it."""
    regs, wr = regs_of([ln for b in comp for ln in bodies[b]])
    flush, inside = store(wr), set(comp)
    order = [entry] + sorted(b for b in comp if b != entry)
    place = {b: i for i, b in enumerate(order)}
    targets = sorted({int(m.group(1), 16) for b in comp for ln in bodies[b] for m in DIRECT_RE.finditer(ln)
                      if m.group(3) in inside})
    hints = ' | '.join('g_spu_stack_reset_hint[%du]' % ((t >> 2) & 1023) for t in targets) or '0'
    out = []
    if regs:
        out += ['        u128 %s; %s' % (', '.join('r%d' % n for n in regs), MARK),
                '        ' + ' '.join('r%d = ctx->gpr[%d];' % (n, n) for n in regs)]
    out += ['        uint8_t* const rg_ls = ctx->ls; (void)rg_ls;',
            '        const int rg_fast = RG_FAST(ctx, %s); (void)rg_fast;' % hints]
    for b in order:
        out.append('rg_%s: ;' % b)
        for ln in bodies[b]:
            st = ln.strip()
            if is_comment(st):
                continue

            def edge(m):
                pc, fn, tgt = m.groups()
                if tgt not in inside:
                    return '{ %s SPU_DIRECT(ctx, %s, %s); }' % (flush, pc, fn)
                back = 'RG_FRESH(); ' if place[tgt] <= place[b] else ''
                return ('{ ctx->pc = %s; RG_TICK(%s); if (__builtin_expect(rg_fast || RG_DIRECT_OK(ctx, %s), 1)) { %sgoto rg_%s; } '
                        '%s SPU_DIRECT(ctx, %s, %s); }' % (pc, flush, pc, back, tgt, flush, pc, fn))
            st = locals_of(st)             # first: what follows adds stores to ctx->gpr
            st = GOTO_RE.sub(lambda m: '{ RG_TICK(%s); RG_FRESH(); goto %s; }' % (flush, m.group(1)), st)
            st = LABEL_RE.sub(lambda m: 'rg_%s_loc_%s' % (b, m.group(1)), st)
            st = DIRECT_RE.sub(edge, st)
            st = RET_RE.sub(lambda m: '{ %s %s }' % (flush, m.group(0)), st)
            out.append('        ' + st)
        out.append('        %s return;' % flush)        # a block without a transfer at its end went back to the drain loop
    return out


def loop_spans(b, code):
    """The loops inside a block that holds something else as well: [(first, last index, label)]. Only a part from a
    label to the last goto back to it, with nothing but plain statements, no way out, no jump into it."""
    out, pos = [], 0
    for lab, ln in enumerate(code):
        m = re.fullmatch(r'(loc_[0-9A-F]+):', ln.strip())
        if not m or lab < pos:
            continue
        name = m.group(1)
        gos = [i for i, x in enumerate(code) if 'goto %s;' % name in x]
        if not gos or gos[0] < lab:
            continue
        last = gos[-1]
        part = code[lab:last + 1]
        if not all(plain(x) and not DIRECT_RE.search(x) and not RET_RE.search(x) for x in part) or not balanced(part):
            continue
        if any(g != name for x in part for g in GOTO_RE.findall(x)) or \
                any(re.fullmatch(r'loc_[0-9A-F]+:', x.strip()) for x in part[1:]):
            continue
        if not regs_of(part)[0]:
            continue
        out.append((lab, last, name))
        pos = last + 1
    return out


def span_code(part):
    regs, wr = regs_of(part)
    out = ['        { u128 %s; %s' % (', '.join('r%d' % n for n in regs), MARK),
           '        ' + ' '.join('r%d = ctx->gpr[%d];' % (n, n) for n in regs),
           '        uint8_t* const rg_ls = ctx->ls; (void)rg_ls;']
    for ln in part:
        if not is_comment(ln):
            out.append(GOTO_RE.sub(lambda m: '{ RG_TICK(%s); RG_FRESH(); goto %s; }' % (store(wr), m.group(1)), locals_of(ln)))
    return out + ['        %s }' % store(wr)]


def ticked(code):
    return [GOTO_RE.sub(lambda m: '{ RG_TICK(); goto %s; }' % m.group(1), ln) for ln in code]


def convert(text, blocks=0, check=False):
    """-> (new text, [what was done])"""
    if MARK in text or 'patch_lifted_regions' in text:
        raise ValueError('already converted')
    lines = text.split('\n')
    prefix, spans = parse(lines)
    if not spans:
        raise ValueError('no lifted functions found')
    bodies = {pc: body(lines, sp) for pc, sp in spans.items()}
    edges = {pc: [m.group(3) for ln in b for m in DIRECT_RE.finditer(ln)] for pc, b in bodies.items()}
    preds = {}
    for a, ts in edges.items():
        for t in ts:
            preds.setdefault(t, set()).add(a)
    good = {pc for pc, b in bodies.items() if int(pc, 16) and all(plain(ln) for ln in b) and balanced(b)}
    loops_itself = {pc for pc, b in bodies.items() if any(GOTO_RE.search(ln) for ln in b) or pc in edges[pc]}
    new, part, log = {}, {}, []            # entry -> its set; block -> [(first, last, label)]
    for comp in sccs(list(bodies), edges):
        b = comp[0]
        if len(comp) == 1:
            if b in good and (b in loops_itself or (blocks and len([x for x in bodies[b] if not is_comment(x)]) >= blocks)):
                new[b] = comp
                log.append('%s %s' % ('loop' if b in loops_itself else 'block', b))
            elif b not in good:
                s = loop_spans(b, bodies[b])
                if s:
                    part[b] = s
                    log += ['loop %s inside %s' % (n[4:], b) for _, _, n in s]
            continue
        if not all(x in good for x in comp):
            for x in comp:                 # the set as a whole stays, a loop inside one of its blocks may still do
                if x in good and any(GOTO_RE.search(ln) for ln in bodies[x]):
                    new[x] = [x]
                    log.append('loop %s' % x)
                elif x not in good:
                    s = loop_spans(x, bodies[x])
                    if s:
                        part[x] = s
                        log += ['loop %s inside %s' % (n[4:], x) for _, _, n in s]
                elif blocks and len(bodies[x]) >= blocks:
                    new[x] = [x]
                    log.append('block %s' % x)
            continue
        entries = [x for x in comp if preds.get(x, set()) - set(comp)] or [min(comp)]
        for e in entries:
            new[e] = comp
        log.append('loop of %d blocks %s, entered at %s' % (len(comp), min(comp), ','.join(sorted(entries))))

    out, extra, table = [], [], []
    starts = {spans[pc][0]: pc for pc in list(new) + list(part)}
    done_ref = set()

    def desc(rid, name, fresh, blk):
        extra.append('static const rgc_block rgc_b_%s[] = { %s };' % (rid, ', '.join('{ %s, %s }' % x for x in blk)))
        extra.append('static rgc_region rgc_r_%s = { "%s", %s, rgc_b_%s, %d, 0, 0, 0 };' % (rid, name, fresh, rid, len(blk)))
        table.append('&rgc_r_%s' % rid)

    i = 0
    while i < len(lines):
        pc = starts.get(i)
        if pc is None:
            out.append(lines[i]); i += 1
            continue
        i = spans[pc][1] + 1
        fn, sig = prefix + pc, '(spu_context* ctx) {'
        if pc in new:
            if not check:
                out += ['void %s%s' % (fn, sig)] + region(pc, new[pc], bodies) + ['}']
                continue
            for b in new[pc]:
                if b not in done_ref:
                    done_ref.add(b)
                    out += ['static void rgc_ref_%s%s' % (b, sig)] + ticked(bodies[b]) + ['}']
            out += ['static void rgc_new_%s%s' % (pc, sig)] + region(pc, new[pc], bodies) + ['}']
            desc(pc, pc, 'rgc_new_' + pc, [(prefix + b, 'rgc_ref_' + b) for b in [pc] + [x for x in new[pc] if x != pc]])
            out += extra[-2:]; del extra[-2:]
            out += ['void %s%s' % (fn, sig), '        if (rgc_due()) { rgc_call(&rgc_r_%s, ctx); return; }' % pc,
                    '        __attribute__((musttail)) return rgc_new_%s(ctx);' % pc, '}']
            continue
        b, pos, code = bodies[pc], 0, []
        for first, last, name in part[pc]:
            code += b[pos:first]
            piece = b[first:last + 1]
            if check:
                rid = '%s_%s' % (pc, name[4:])
                out += ['static void rgc_ref_%s%s' % (rid, sig)] + ticked(piece) + ['}']
                out += ['static void rgc_new_%s%s' % (rid, sig)] + span_code(piece) + ['}']
                desc(rid, rid, 'rgc_new_' + rid, [('0', 'rgc_ref_' + rid)])
                out += extra[-2:]; del extra[-2:]
                code.append('        if (rgc_due()) rgc_call(&rgc_r_%s, ctx); else rgc_new_%s(ctx);' % (rid, rid))
            else:
                code += span_code(piece)
            pos = last + 1
        out += ['void %s%s' % (fn, sig)] + code + b[pos:] + ['}']

    head = '#include "spu_helpers.h"\n'
    text = '\n'.join(out)
    if text.count(head) != 1:
        raise ValueError('no #include "spu_helpers.h" line to put spu_regions_rt.h after')
    protos = ''
    if check:                              # the table names public functions before their definitions
        protos = ''.join('void %s%s(spu_context* ctx);\n' % (prefix, b) for b in sorted(done_ref))
        rest = sorted(pc for pc in good if pc not in new and not any(GOTO_RE.search(ln) for ln in bodies[pc]))
        text += ('\n#ifdef SPU_RG_TEST   /* tests/spu_regions_main.c */\n'
                 'rgc_region* const spu_rg_regions[] = { %s 0 };\n'
                 'const struct { unsigned pc; rgc_fn fn; } spu_rg_blocks[] = { %s { 0, 0 } };\n#endif\n'
                 % (''.join(t + ', ' for t in table), ''.join('{ 0x%s, %s%s }, ' % (b, prefix, b) for b in rest)))
    text = text.replace(head, head + '#include "spu_regions_rt.h"   ' + MARK + '\n' + protos, 1)
    text = ('#define SPU_RG_CHECK 1\n' if check else '') + '#define SPU_LS_NODIAG 1\n#define SPU_LS_SSE 1\n#define SPU_SHUFB_DIRECT 1\n' + text
    return text, log


def write_if_changed(path, data):
    try:
        with open(path, 'rb') as f:
            if f.read() == data:
                return False
    except OSError:
        pass
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)
    return True


def read(path):
    with open(path, 'rb') as f:
        return f.read().replace(b'\r\n', b'\n')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('src'); ap.add_argument('dst')
    ap.add_argument('--images', default='6,7,8')
    ap.add_argument('--blocks', type=int, default=0)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('-v', action='store_true', help='name every region')
    a = ap.parse_args(argv)
    made = []
    for n in re.split(r'[,;\s]+', a.images.strip()):
        d = glob.glob(os.path.join(a.src, 'spu_%04d_at_*' % int(n)))
        if len(d) != 1:
            sys.exit('spu_regions: image %s: %d folders spu_%04d_at_* in %s' % (n, len(d), int(n), a.src))
        try:
            text, log = convert(read(os.path.join(d[0], 'spu_recomp.c')).decode('utf-8', 'surrogateescape'), a.blocks, a.check)
        except ValueError as e:
            sys.exit('spu_regions: image %s: %s' % (n, e))
        name = os.path.basename(d[0])
        for f, data in (('spu_recomp.c', text.encode('utf-8', 'surrogateescape')), ('spu_recomp.h', read(os.path.join(d[0], 'spu_recomp.h')))):
            write_if_changed(os.path.join(a.dst, name, f), data)
        made.append(name)
        print('spu_regions: %s: %d loops, %d blocks' % (name, sum(x.startswith('loop') for x in log), sum(x.startswith('block') for x in log)))
        if a.v:
            print('\n'.join('  ' + x for x in log))
    if os.path.isdir(a.dst):               # an image taken off the list must not leave its old copy in the build
        for d in os.listdir(a.dst):
            if re.fullmatch(r'spu_\d{4}_at_[0-9A-F]+', d) and d not in made:
                for f in ('spu_recomp.c', 'spu_recomp.h'):
                    if os.path.isfile(os.path.join(a.dst, d, f)):
                        os.remove(os.path.join(a.dst, d, f))
    return 0


if __name__ == '__main__':
    sys.exit(main())
