"""Compare how the pieces of broken objects move in two or more runs (DES_BREAK_TRACE, project/ds_break_test.cpp, NOTES fix 389).
  python -B tools/break_trace.py <name>=<file> <name>=<file> ... [--event N]
A piece is known by the place it starts from, so the same piece is found in every run. For every break: how long after the break a
piece gets into the physics and moves 1 cm, how far the pieces are after some times, how fast they are at the end, and how far the
same piece is from its place in the first run named. Two equal runs show how much of that is chance."""
import sys
import numpy as np
D = np.dtype([('i', '<u4'), ('t', '<u4'), ('f', '<u4'), ('p', '<f4', 3), ('v', '<f4', 3)])
AT = (0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 4.0)

def read(path):
    b = np.fromfile(path, np.uint8); a = b[:len(b) // D.itemsize * D.itemsize].view(D)
    first = a[(a['f'] & 4) != 0]; events = []                    # pieces that appear within 1 s of each other are one break
    for r in first:
        if not events or (int(r['t']) - events[-1][0]) > 1500000: events.append((int(r['t']), []))
        events[-1][1].append(int(r['i']))
    here = np.zeros(len(first) + 1, bool); np.logical_or.at(here, a['i'], (a['f'] & 1) != 0)
    events = [(t0, ids) for t0, ids in events if here[ids].mean() > 0.2]     # the others: objects of a map that was being loaded
    order = np.argsort(a['i'], kind='stable'); a = a[order]
    cut = np.searchsorted(a['i'], np.arange(len(first) + 1)); return [(t0, ids) for t0, ids in events], a, cut

def pieces(run, k):
    """for one break: start place -> (delay into the world, delay until 1 cm, places at AT, speed at the end), times from the piece's own request"""
    events, a, cut = run
    if k >= len(events): return {}
    out = {}
    for i in events[k][1]:
        r = a[cut[i]:cut[i + 1]]; t = (r['t'] - r['t'][0]) / 1e6; p0 = r['p'][0]
        d = np.sqrt(((r['p'] - p0) ** 2).sum(1)); inn = np.flatnonzero(r['f'] & 1); mv = np.flatnonzero(d > 0.01)
        gone = not r['f'][-1] & 1                                # out of the physics: it lies still where it was seen last
        at = [r['p'][np.searchsorted(t, x)] if t[-1] >= x else r['p'][-1] if gone else np.full(3, np.nan) for x in AT]
        key = tuple(np.round(p0.astype(float), 2)); n = 0
        while key + (n,) in out: n += 1                          # some pieces start at one place
        out[key + (n,)] = (t[inn[0]] if len(inn) else np.nan, t[mv[0]] if len(mv) else np.nan, np.array(at), float(np.sqrt((r['v'][-1] ** 2).sum())), p0, t[-1], bool(r['f'][-1] & 1))
    return out

def place_keys(run, k):
    events, a, cut = run
    return {tuple(np.round(a['p'][cut[i]].astype(float), 2)) for i in events[k][1]}

def align(ref, run):
    """the breaks of a run in the order of the first one's: by the most pieces that start at the same places, then by time"""
    A = [place_keys(ref, k) for k in range(len(ref[0]))]; free = list(range(len(run[0]))); B = {k: place_keys(run, k) for k in free}; out = []
    for k, want in enumerate(A):
        c = [(len(want & B[j]), -abs(run[0][j][0] - run[0][0][0] - ref[0][k][0] + ref[0][0][0]), j) for j in free if len(want & B[j]) > 0.3 * min(len(want), len(B[j]))]
        c = [x for x in c if -x[1] < 5e6]
        if c: j = max(c)[2]; free.remove(j); out.append(run[0][j])
        else: out.append((0, []))
    return out, run[1], run[2]

def main():
    only = None; args = sys.argv[1:]
    if '--event' in args: k = args.index('--event'); only = int(args[k + 1]); del args[k:k + 2]
    runs = [(x.split('=', 1)[0], read(x.split('=', 1)[1])) for x in args]
    runs = [runs[0]] + [(n, align(runs[0][1], r)) for n, r in runs[1:]]
    ms = lambda x: '%5.0f' % (1000 * x)
    for k in range(max(len(r[0]) for _, r in runs)):
        if only is not None and k != only: continue
        ref = None
        for name, run in runs:
            P = pieces(run, k)
            if P and name == runs[0][0]: print('-- %.1f s after the first break' % ((run[0][k][0] - run[0][0][0]) / 1e6))
            if not P: print('break %d %-8s nothing' % (k + 1, name)); continue
            v = list(P.values()); inn = np.array([x[0] for x in v]); mv = np.array([x[1] for x in v]); places = np.array([x[2] for x in v]); p0 = np.array([x[4] for x in v])
            far = np.sqrt(((places - p0[:, None]) ** 2).sum(2)); end = np.array([x[3] for x in v])
            q = lambda a, c: np.nanpercentile(a, c) if np.isfinite(a).any() else np.nan
            print('break %d %-8s %4d pieces | in the world after ms: middle %s, 99%% %s, last %s, never %d | 1 cm away after ms: middle %s, 90%% %s, never %d | faster than 5 cm/s at the end %d, out of the world %d, bad numbers %d'
                  % (k + 1, name, len(v), ms(q(inn, 50)), ms(q(inn, 99)), ms(q(inn, 100)), np.isnan(inn).sum(), ms(q(mv, 50)), ms(q(mv, 90)), np.isnan(mv).sum(), (end > 0.05).sum(),
                     sum(not x[6] for x in v), int((~np.isfinite(np.array([x[3] for x in v]))).sum())))
            print('    way made, m, middle / 90%:    ' + '  '.join('%gs %.2f/%.2f' % (t, q(far[:, j], 50), q(far[:, j], 90)) for j, t in enumerate(AT)))
            print('    height over the start, m:    ' + '  '.join('%gs %+.2f' % (t, q(places[:, j, 1] - p0[:, 1], 50)) for j, t in enumerate(AT)))
            if ref is None: ref = P; continue
            same = [c for c in P if c in ref]
            if not same: continue
            d = np.sqrt(((np.array([P[c][2] for c in same]) - np.array([ref[c][2] for c in same])) ** 2).sum(2))
            print('    against %s, %d same pieces: ' % (runs[0][0], len(same)) + '  '.join('%gs %.3f/%.2f' % (t, q(d[:, j], 50), q(d[:, j], 90)) for j, t in enumerate(AT)))

if __name__ == '__main__': main()
