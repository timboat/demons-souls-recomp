#!/usr/bin/env python3
"""What did each frame wait for? Reads a PS3_FTRACE file made with PS3_FTRACE_DETAIL=1 (NOTES fix 371).

    python -B tools/ftrace_frames.py <ftrace.txt> --perf perf.txt [--event b3:0:3 ...] [--worst 10] [--dump] [--totals] [--stop 60]

--event <name>:<from s>:<to s>: seconds after an event of the test level (b1 b2 b3 chain all), or "at" for plain trace seconds.
A frame is the time from one Present to the next. For each of the worst ones the script walks backwards from its Present:
the thread that worked there, up to its last wait; from the end of that wait to the thread that ended it (the signal, the
event, the task hand-over, the store into the SPU's reserved line); and so on until the Present before. The pieces add up to the
frame, so they say what the frame was made of. A wait nobody is known to have ended (a lock that is polled, a vblank) is counted
as itself and the walk goes on in the same thread before it.
--totals: also what each thread did in the whole window (waits by kind, SPU tasks by image). --dump: every piece of each frame.
"""
import argparse, bisect, collections, os, re, sys

(SYSCALL, USLEEP, SPU_WAIT, SPU_BUSY, SEMA, SEMA_GAVEUP, DRAIN, FLIP_FIFO, FLIP_REQ, PRESENT, GPU_ENCODE, GPU_WAIT, READBACK,
 GPU_EXEC, HLE, WAKE, SPU_POST, SPU_LOCK, STEP, PART, GPU_LATE) = range(1, 22)
# by number of the lifted image; the runtime's image_id in SPU_BUSY and SPU_POST is one higher
IMAGE = {1: 'command dispatcher', 2: 'particles 2', 3: 'particles 3', 4: 'particles 4', 5: 'particles 5 (cluster draw)', 6: 'Havok integrate',
         7: 'Havok collide', 8: 'Havok query', 9: 'Havok animation', 10: 'synth'}
SEMA_PC = {0x178B8, 0x11BF8, 0x13F18, 0xB538}
# main thread: the parts of a step (return address of the profiler call)
STEP_PART = {0x1BBA4: 'end of step (wait for HighGraphics)', 0x1BAE0: 'wait for the physics step', 0x1BA60: 'physics start (add bodies)', 0x1BAA4: '00515070 (effects)',
             0x1BA1C: 'game logic', 0x1B960: 'step part 2'}
USLEEP_AT = {0x10D3B44: 'job queue mutex (usleep poll)', 0x10D0F8C: 'job queue mutex (usleep poll)', 0x10CF834: 'job queue mutex (usleep poll)', 0x10D000C: 'job queue mutex (usleep poll)',
             0xACB0A0: 'reply of the dispatcher'}


def read(path, lo=None, hi=None, kinds=None):
    """(header dict, {tid: name}, {tid: host thread}, spans sorted by start); times in ms; lo, hi in s"""
    names, hts, spans, head = {}, {}, [], {}
    lo = -1e30 if lo is None else lo * 1e6
    hi = 1e30 if hi is None else hi * 1e6
    with open(path) as f:
        for line in f:
            c = line[0]
            if c == '#':
                head = {k: float(v) for k, v in re.findall(r'(\w+)=([-\d.]+)', line)}
            elif c == 'T':
                p = line.rstrip('\n').split(' ', 2); names[int(p[1])] = p[2]
            elif c == 'H':
                p = line.split(); hts[int(p[1])] = int(p[2])
            else:
                p = line.split()
                if kinds and int(p[0]) not in kinds: continue
                t0, t1 = float(p[4]), float(p[5])
                if t1 < lo or t0 > hi:
                    continue
                spans.append((t0 / 1e3, t1 / 1e3, int(p[0]), int(p[1]), int(p[2], 16), int(p[3], 16), int(p[6], 16), int(p[7]), int(p[8])))
    spans.sort()
    return head, names, hts, spans


def events(perf, base_us):
    """{'b1': s, ...} of a test level run, on the trace clock"""
    t = []
    with open(perf, errors='replace') as f:
        for line in f:
            p = line.split()
            if len(p) > 2 and p[0] == '#' and p[2] in ('break', 'boom'):
                try: x = int(p[1])
                except ValueError: continue
                if not t or x - t[-1] > 3000000: t.append(x)
    return {n: (x - base_us) / 1e6 for n, x in zip(('b1', 'b2', 'b3', 'chain', 'all'), t)}


def symbols(path):
    """sorted [(rva, name)] of an lld-link /MAP file"""
    out, base = [], 0x140000000
    with open(path, errors='replace') as f:
        for line in f:
            m = re.match(r'\s*Preferred load address is ([0-9A-Fa-f]+)', line)
            if m: base = int(m.group(1), 16); continue
            m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s', line)
            if m: out.append((int(m.group(2), 16) - base, m.group(1)))
    out.sort()
    return out


class Trace:
    """the spans of a window, by host thread"""
    def __init__(self, sp, names, hts):
        self.who = {h: names.get(t, 'ppu%d' % t) for t, h in hts.items()}
        self.busy, self.wait, self.part, self.wake, self.post = (collections.defaultdict(list) for _ in range(5))
        self.pres, self.runs, drain = [], [], []
        for s in sp:
            t0, t1, k, who, a, b, c, cpu, ht = s
            if k == PRESENT: self.pres.append(s); self.who[ht] = 'render thread'; self.rht = ht; self.busy[ht]
            elif k == SPU_BUSY and who >= 64: self.busy[ht].append(s)
            elif k == SPU_POST: self.post[(a, b, c)].append((t0, ht))
            elif k == WAKE: self.wake[(a, c)].append((t0, ht))
            elif k == PART: self.part[ht].append(s)
            elif k == DRAIN: drain.append(s)
            elif k == STEP: self.runs.append(s)
        self.disp = None
        for s in sp:
            t0, t1, k, who, a, b, c, cpu, ht = s
            if k == SPU_WAIT:
                if b in (0x5120, 0x5288): self.disp = ht; self.wait[ht].append((t0, t1, 'command queue empty', 'spu', c))
                elif b in SEMA_PC: self.wait[ht].append((t0, t1, 'job queue empty', 'spu', c))
                else: self.wait[ht].append((t0, t1, 'SPU channel %d at %05X' % (a, b), None, 0))
            elif k == SPU_LOCK: self.wait[ht].append((t0, t1, 'job queue ticket lock', None, 0))
            elif k == GPU_LATE: self.wait[ht].append((t0, t1, 'GPU / pacing', None, 0))
            elif k == USLEEP: self.wait[ht].append((t0, t1, USLEEP_AT.get(b, 'usleep at %08X' % b), 'disp' if b == 0xACB0A0 else None, 0))
            elif k == HLE and a == 0xD06918C4: self.wait[ht].append((t0, t1, 'job queue mutex (in turn)' if b in USLEEP_AT else 'cellSync mutex at %08X' % b, None, 0))   # fix 375: DES_LOCK_TICKET
            elif k == HLE and (a == 0x91066667 or a == 0x1573DC3F): self.wait[ht].append((t0, t1, 'result of the particle tasks' if a == 0x91066667 else 'lwmutex %X' % c, 'fx' if a == 0x91066667 else None, 0))
            elif k == SYSCALL and a in (85, 92, 102, 107, 130):
                by = {85: (87,), 92: (94,), 102: (104,), 107: (108, 109, 110), 130: (130,)}[a]
                self.wait[ht].append((t0, t1, {85: 'event flag', 92: 'semaphore', 102: 'mutex', 107: 'condition', 130: 'event queue'}[a] + ' %x at %08X' % (c, b), by, c))
        if drain:   # the render thread: between two passes over the command list it waits for more commands
            h = drain[0][8]; end = drain[0][1]
            for s in drain[1:]:
                if s[0] - end > .003: self.wait[h].append((end, s[0], 'no commands', 'disp', 0))
                end = max(end, s[1])
        self.wt1 = {}
        for h, L in self.wait.items():
            L.sort(); out = []   # drop waits inside waits, and those of no length
            for w in L:
                if w[1] - w[0] < .0005 or out and w[1] <= out[-1][1]: continue
                out.append(w)
            self.wait[h] = out; self.wt1[h] = [w[1] for w in out]
        self.fx = {h for h, L in self.busy.items() if any(x[4] == 6 for x in L)}
        self.b0 = {h: [x[0] for x in L] for h, L in self.busy.items()}
        self.p0 = {h: [x[0] for x in L] for h, L in self.part.items()}
        self.wk = {k: [x[0] for x in v] for k, v in self.wake.items()}

    def task(self, h, t):
        """the SPU task host thread h ran at t"""
        i = bisect.bisect_right(self.b0.get(h, ()), t) - 1
        return self.busy[h][i] if i >= 0 and self.busy[h][i][1] >= t - .002 else None

    def name(self, h, t):
        if h == self.disp: return 'command dispatcher'
        x = self.task(h, t)
        return 'SPU ' + IMAGE.get(x[4] - 1, 'image %d' % (x[4] - 1)) if x else self.who.get(h, 'thread %d' % h)

    def label(self, h, t0, t1):
        """what this thread worked on, by the part of the step"""
        n = self.name(h, t1)
        if n == 'main':
            L = self.part.get(h, ()); i = bisect.bisect_right(self.p0.get(h, ()), t1) - 1
            while i >= 0 and L[i][0] > t1 - 200:
                if L[i][1] >= (t0 + t1) / 2 >= L[i][0] and L[i][5] in STEP_PART: return n + ': ' + STEP_PART[L[i][5]]
                i -= 1
        return n

    def waker(self, w, h):
        t0, t1, _, by, c = w
        if by == 'spu': return (t1, c) if c else None
        if by == 'disp': return (t1, self.disp) if self.disp else None
        if by == 'fx':
            for x in self.fx:
                if self.task(x, t1 - .001) and self.task(x, t1 - .001)[4] == 6: return t1, x
            return None
        best = None
        for a in by or ():
            L = self.wk.get((a, c)); i = bisect.bisect_right(L, t1) - 1 if L else -1
            while i >= 0 and self.wake[(a, c)][i][1] == h: i -= 1
            if i >= 0 and L[i] >= t0 and (not best or L[i] > best[0]): best = self.wake[(a, c)][i]
        return best

    def path(self, h, t, stop):
        """[(ms, label, t0, t1)] backwards from t to stop"""
        out = []
        for _ in range(20000):
            if t <= stop: break
            x = self.task(h, t); low = max(stop, x[0] if x and h != self.disp else stop)
            L = self.wait.get(h, ()); i = bisect.bisect_right(self.wt1.get(h, ()), t + .0002) - 1
            while i >= 0 and L[i][0] >= t: i -= 1
            w = L[i] if i >= 0 and L[i][1] > low else None
            a = min(w[1], t) if w else low
            if t > a: out.append((t - a, self.label(h, a, t), a, t))
            if not w:
                if low <= stop: break
                P = self.post.get((x[4], x[5], x[6]), ()); i = bisect.bisect_right(P, (x[0] + 1e-6, 1 << 40)) - 1   # who handed the task over
                if i < 0: out.append((low - stop, '? before ' + self.name(h, t), stop, low)); break
                if low - P[i][0] > 0: out.append((min(low - P[i][0], low - stop), 'task start: ' + self.name(h, t), P[i][0], low))
                t, h = P[i]; continue
            v = self.waker(w, h)
            if v and v[1] != h and v[1]:
                if a - v[0] > 0: out.append((a - max(stop, v[0]), 'wake-up of ' + self.name(h, t), v[0], a))
                t, h = min(v[0], t), v[1]
            else:
                b = max(stop, w[0]); out.append((a - b, 'WAIT ' + self.name(h, t) + ': ' + w[2], b, a)); t = b
        return out


def fold(p):
    c = collections.Counter()
    for ms, l, _, _ in p: c[l] += ms
    return c


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('ftrace'); ap.add_argument('--perf'); ap.add_argument('--event', action='append')
    ap.add_argument('--worst', type=int, default=10); ap.add_argument('--dump', action='store_true'); ap.add_argument('--totals', action='store_true'); ap.add_argument('--all', action='store_true')
    o = ap.parse_args()
    with open(o.ftrace) as f: base = float(re.search(r'base_us=([\d.]+)', f.readline())[1])
    ev = events(o.perf, base) if o.perf else {}
    for e in o.event or ['b3:0:3']:
        n, a, b = e.split(':'); z = 0 if n == 'at' else ev[n]; a = z + float(a); b = z + float(b)
        _, names, hts, sp = read(o.ftrace, a - .4, b + .1); T = Trace(sp, names, hts)
        fr = [(y[1] - x[1], x[1], y[1], y[4], y[6]) for x, y in zip(T.pres, T.pres[1:]) if a * 1e3 <= y[1] <= b * 1e3]
        L = sorted(fr, reverse=True)
        if not o.all: L = L[:o.worst]
        print('\n######## %s: %d frames in %.1f s, longest %.1f ms; %d looked at, %.1f ms together' % (e, len(fr), b - a, fr and max(fr)[0] or 0, len(L), sum(x[0] for x in L)))
        tot = collections.Counter()
        for ms, t0, t1, no, draws in L:
            p = T.path(T.rht, t1, t0); c = fold(p); tot.update(c)
            if not o.all: print('%6.1f ms at %+.3f s, %d draws: ' % (ms, t1 / 1e3 - z, draws) + ' | '.join('%s %.1f' % (k, v) for k, v in c.most_common(9) if v >= .1))
            if o.dump:
                for m, l, x, y in reversed(p): print('        %8.3f %+8.3f  %s' % (x - t0, m, l))
        print('  -- together:')
        for k, v in tot.most_common(25):
            if v >= .3: print('  %8.1f ms %5.1f%%  %s' % (v, 100 * v / max(1e-9, sum(x[0] for x in L)), k))
        if o.totals:
            print('  -- threads, ms per frame (%d frames):' % len(fr)); N = max(1, len(fr)); lo, hi = a * 1e3, b * 1e3
            c = collections.Counter(); j = collections.Counter(); jc = collections.Counter(); jw = collections.defaultdict(collections.Counter); tn = collections.Counter()
            for h, W in T.busy.items():
                for s in W:
                    if s[1] < lo or s[0] > hi: continue
                    k = 1.0 if s[0] >= lo and s[1] <= hi else (min(hi, s[1]) - max(lo, s[0])) / (s[1] - s[0])
                    j[s[4]] += (s[1] - s[0]) * k; jc[s[4]] += s[7] / 1e3 * k; tn[s[4]] += 1
            for h, W in T.wait.items():
                for w in W:
                    d = min(hi, w[1]) - max(lo, w[0])
                    if d <= 0: continue
                    x = T.task(h, w[1])
                    if x and h != T.disp: jw[x[4]][w[2]] += d
                    else: c[(T.name(h, w[1]), w[2])] += d
            for k in sorted(j): print('  SPU %-28s %5d tasks  %7.2f ms wall  %7.2f ms CPU   waits: %s' % (IMAGE.get(k - 1, k), tn[k], j[k] / N, jc[k] / N, ', '.join('%s %.2f' % (x, v / N) for x, v in jw[k].most_common(4))))
            for (h, w), v in c.most_common(40):
                if v / N >= .05 and (h in ('main', 'HighGraphics', 'Havok PPU Thread', 'render thread', 'command dispatcher', 'ChrInsManThread::Thread')): print('  %-28s %7.2f ms  %s' % (h, v / N, w))


if __name__ == '__main__': main()
