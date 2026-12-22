#!/usr/bin/env python3
"""Which functions was each thread in? Reads the PS3_TPROF samples of a Windows build with /MAP (NOTES fix 371), together with the
PS3_FTRACE file of the same run (thread names, which SPU task a host thread ran, the presents).

    python -B tools/tprof_samples.py <tprof.txt> <ftrace.txt> <DemonsSoulsRecomp.map> [--perf perf.txt] [--event b3:0:3 ...]
                                     [--names names.tsv] [--thread main|Havok|HighGraphics|render|img7 ...] [--top N] [--incl]

--event <name>:<from s>:<to s> after the break (b1 b2 b3 chain all, or "at" for plain trace seconds). Numbers are ms of CPU: each
sample carries what its thread used since the sampler's last look. A sample in a system call counts when the thread ran for most
of the time since the last look (it polls); else it sleeps, and its CPU is spread over the others. "self" = the innermost guest function, the runtime helpers it was in counted to it;
"incl" = anywhere on the stack.
"""
import argparse, bisect, collections, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ftrace_frames as F

# the two waits of Havok's SPU job queue: the loop round the ticket lock (fix 245) and round the empty queue (fix 144)
LOCK = {6: (0x17A0C,), 7: (0x11E0C,), 8: (0x1412C,), 9: (0xB68C,)}
SEMA = {6: (0x178B8, 0x1781C), 7: (0x11BF8, 0x11B5C), 8: (0x13F18, 0x13E7C), 9: (0xB538, 0xB49C)}
SPU_FN = re.compile(r'spu_00(\d\d)_at_\w+?_spu_func_([0-9A-Fa-f]+)')
PPU_FN = re.compile(r'\?func_([0-9A-F]{8})@@')
LINE = ('spu_lockline_lock', 'spu_lockline_lock_slow')     # the one lock round every reservation and coherent store


class Sym:
    def __init__(self, map_path, names=None):
        s = F.symbols(map_path); self.a = [x[0] for x in s]; self.n = [x[1] for x in s]; self.memo = {}; self.nm = {}
        if names:
            for l in open(names, encoding='utf8'):
                w = l.split('\t')
                if l[0] != '#': self.nm[int(w[0], 16)] = w[1]

    def __call__(self, rva):
        """('spu', image, address) | ('ppu', address, name) | ('rt', name)"""
        r = self.memo.get(rva)
        if r is None:
            i = bisect.bisect_right(self.a, rva) - 1; n = self.n[i] if i >= 0 else '?'
            m = SPU_FN.search(n)
            if m: r = ('spu', int(m[1]), int(m[2], 16))
            else:
                m = PPU_FN.match(n)
                if m: a = int(m[1], 16); r = ('ppu', a, self.nm.get(a, ''))
                else:
                    m = re.match(r'\?(\w+)@@', n); r = ('rt', m[1] if m else n)
            self.memo[rva] = r
        return r


def load(path, sym):
    """{host thread: [(t ms, cpu ms, how, frames)]}; how: '' running, '-' in a system call, '+' in another module"""
    out = collections.defaultdict(list)
    with open(path) as f:
        for l in f:
            if l[0] == '#': continue
            p = l.split(); how = p[3] if p[3] in '-+' else ''
            pc = [int(x, 16) for x in p[4 if how else 3:]]
            out[int(p[0])].append((float(p[1]) / 1e3, min(float(p[2]), 5000) / 1e3, how, [sym(x if k == 0 and not how else x - 1) for k, x in enumerate(pc)]))
    return out


def label(x):
    return 'spu%d:%05X' % x[1:] if x[0] == 'spu' else 'func_%08X %s' % x[1:] if x[0] == 'ppu' else x[1]


def kind_spu(fr):
    """what a SPU job thread was doing: lock / sema / line / dispq / work"""
    rt = [x[1] for x in fr if x[0] == 'rt']; sp = next((x for x in fr if x[0] == 'spu'), None)
    if sp and sp[2] in LOCK.get(sp[1], ()) or 'spu_getllar_poll_wait' in rt: return 'ticket lock'
    if 'spu_rdch_lr_wait' in rt or sp and sp[2] in SEMA.get(sp[1], ()): return 'empty queue'
    if 'spu_rdch_dispq_wait' in rt: return 'dispatcher queue empty'
    if fr and fr[0][0] == 'rt' and fr[0][1] in LINE: return 'line lock'
    return 'work'


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('tprof'); ap.add_argument('ftrace'); ap.add_argument('map'); ap.add_argument('--perf'); ap.add_argument('--names')
    ap.add_argument('--event', action='append'); ap.add_argument('--thread', action='append'); ap.add_argument('--top', type=int, default=25); ap.add_argument('--incl', action='store_true')
    o = ap.parse_args(); sym = Sym(o.map, o.names)
    head, names, hts, sp = F.read(o.ftrace, kinds={F.SPU_BUSY, F.PRESENT, F.STEP}); S = load(o.tprof, sym); iv = float(re.search(r'interval_us (\d+)', open(o.tprof).readline())[1]) / 1e3
    ev = F.events(o.perf, head['base_us']) if o.perf else {}
    who = {h: names.get(t, 'ppu%d' % t) for t, h in hts.items()}
    pres = [s for s in sp if s[2] == F.PRESENT]
    if pres: who[pres[0][8]] = 'rsx render'
    busy = collections.defaultdict(list)
    for s in sp:
        if s[2] == F.SPU_BUSY and s[3] >= 64: busy[s[8]].append(s)
    for w in o.event or ['b3:0:3']:
        n, a, b = w.split(':'); t0 = (0 if n == 'at' else ev[n]) * 1e3; a = t0 + float(a) * 1e3; b = t0 + float(b) * 1e3
        fr = [s[1] for s in pres if a <= s[1] <= b]; print('\n######## %s: %.3f to %.3f s of the trace, %d frames, longest %.1f ms' % (w, a / 1e3, b / 1e3, len(fr), max([y - x for x, y in zip(fr, fr[1:])] or [0])))
        # one bucket per PPU thread, one per SPU image
        B = collections.defaultdict(list); slept = collections.Counter(); tot = collections.Counter()
        for h, L in S.items():
            lo = bisect.bisect_left(L, (a,)); hi = bisect.bisect_left(L, (b,)); J = busy.get(h); J0 = [x[0] for x in J] if J else []
            for t, c, how, f in L[lo:hi]:
                if J is not None or h not in who:
                    im = next((x[1] for x in f if x[0] == 'spu'), None)
                    if im is None and J:
                        k = bisect.bisect_right(J0, t) - 1
                        im = J[k][4] if k >= 0 and J[k][1] >= t else None
                    key = 'img%s %s' % (im, F.IMAGE.get(im, '')) if im is not None else who.get(h, 'other thread %d' % h)
                else: key = who[h]
                tot[key] += c
                if how == '-' and c < .5 * iv: slept[key] += c; continue
                B[key].append((c, how, f, t))
        for key, L in sorted(B.items(), key=lambda x: -tot[x[0]]):
            if o.thread and not any(x.lower() in key.lower() for x in o.thread): continue
            run = sum(x[0] for x in L) or 1e-9; k = tot[key] / run
            if tot[key] < 0.5: continue
            print('\n== %s: %.1f ms of CPU (%.0f%% of a core), %d samples' % (key, tot[key], 100 * tot[key] / (b - a), len(L)))
            if key.startswith('img'):
                c = collections.Counter()
                for w1, how, f, t in L: c[kind_spu(f)] += w1 * k
                print('   ' + '   '.join('%s %.1f ms (%.0f%%)' % (x, v, 100 * v / tot[key]) for x, v in c.most_common()))
            for title, fn in (('self', lambda f: [next((x for x in f if x[0] != 'rt'), f[0] if f else ('rt', '?'))]),
                              ('innermost of all', lambda f: f[:1]), ('incl', lambda f: set(x for x in f if x[0] != 'rt'))):
                if title == 'incl' and not o.incl: continue
                c = collections.Counter()
                for w1, how, f, t in L:
                    for x in fn(f): c[(x, how if title == 'innermost of all' else '')] += w1 * k
                print('   -- ' + title)
                for (x, h2), v in c.most_common(o.top): print('   %8.1f ms %5.1f%%  %s%s' % (v, 100 * v / tot[key], label(x), {'+': ' (in another module)', '-': ' (in a system call)'}.get(h2, '')))


if __name__ == '__main__': main()
