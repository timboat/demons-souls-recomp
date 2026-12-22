"""Report on an Android performance run (the app's "Performance recording"; NOTES fix 364).

usage: android_perf_report.py <run folder> [-o report.md] [--top N]
       android_perf_report.py <recording.zip>                               (what SHARE RECORDING in the app makes)
       android_perf_report.py <folder with a perf\\ or logs\\perf\\ subfolder>   (the newest run in it)

A run folder (android/perf_recorder.cpp) holds info.txt, frames.csv (one line per presented frame), events.csv (the
game's own notes and the marks), system.jsonl (every second: threads, clocks, memory, thermal), hitches.jsonl and
marks.jsonl. The report is plain markdown on stdout (or -o): the run, the frame rate per area, the worst hitches with
what the threads were doing, then a ranked list of likely causes with the numbers behind each.
"""
import argparse
import csv
import glob
import json
import math
import os
import shutil
import statistics
import sys
import tempfile
import zipfile

# Map areas (map/mAA_*), as tools/perf_report.py has them.
AREAS = {1: 'Nexus', 2: 'Boletarian Palace', 3: 'Shrine of Storms', 4: 'Tower of Latria',
         5: 'Valley of Defilement', 6: 'Stonefang Tunnel', 8: 'tutorial'}

CLUSTER_NAMES = {2: ['little', 'big'], 3: ['little', 'mid', 'prime'], 4: ['little', 'mid', 'big', 'prime']}


def pct(vals, p):
    if not vals:
        return 0.0
    s = sorted(vals)
    k = (len(s) - 1) * p / 100.0
    lo, hi = int(math.floor(k)), int(math.ceil(k))
    return s[lo] + (s[hi] - s[lo]) * (k - lo)


def mean(v):
    return sum(v) / len(v) if v else 0.0


def pearson(xs, ys):
    n = len(xs)
    if n < 20:
        return 0.0
    mx, my = mean(xs), mean(ys)
    sx = math.sqrt(sum((x - mx) ** 2 for x in xs))
    sy = math.sqrt(sum((y - my) ** 2 for y in ys))
    if sx == 0 or sy == 0:
        return 0.0
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / (sx * sy)


def find_run(path):
    """The run folder: path itself, or the newest run below it."""
    if os.path.isfile(os.path.join(path, 'frames.csv')):
        return path
    for sub in ('', 'perf', os.path.join('logs', 'perf')):
        d = os.path.join(path, sub)
        runs = sorted(r for r in glob.glob(os.path.join(d, '*')) if os.path.isfile(os.path.join(r, 'frames.csv')))
        if runs:
            return runs[-1]
    raise SystemExit('no run folder (frames.csv) in ' + path)


RUN_FILES = ('info.txt', 'frames.csv', 'events.csv', 'system.jsonl', 'hitches.jsonl', 'marks.jsonl')


def unzip_run(path, folder):
    """The run in a recording's zip, its six files only, put into folder. Names in the zip are never used as paths."""
    with zipfile.ZipFile(path) as z:
        name = os.path.splitext(os.path.basename(path))[0]
        dst = os.path.join(folder, name)
        os.makedirs(dst)
        for n in z.namelist():
            base = n.replace('\\', '/').rsplit('/', 1)[-1]
            if base in RUN_FILES:
                with z.open(n) as src, open(os.path.join(dst, base), 'wb') as out:
                    shutil.copyfileobj(src, out)
    return find_run(dst)


def read_csv(path):
    rows = []
    if not os.path.isfile(path):
        return rows
    with open(path, encoding='utf-8', errors='replace', newline='') as f:
        for r in csv.DictReader(f):
            try:
                if any(v is None for v in r.values()) or None in r:   # a line cut off by the app being closed
                    continue
                rows.append({k: (float(v) if k != 'flag' else v) for k, v in r.items() if k})
            except ValueError:
                continue   # a line cut off by the app being closed
    return rows


def read_jsonl(path):
    out = []
    if not os.path.isfile(path):
        return out
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                out.append(json.loads(line))
            except ValueError:
                pass
    return out


def read_info(path):
    info = {}
    sect = ''
    if not os.path.isfile(path):
        return info, {}
    env = {}
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.rstrip('\n')
            if line.startswith('['):
                sect = line.strip('[]')
                continue
            if sect == 'environment':
                if '=' in line:
                    k, v = line.split('=', 1)
                    env[k] = v
            elif sect in ('', 'java') and ':' in line:
                k, v = line.split(':', 1)
                info.setdefault(k.strip(), v.strip())
    return info, env


def area_name(a, b):
    if a < 0:
        return 'unknown'
    n = AREAS.get(int(a))
    return '%d,%d%s' % (a, b, ' ' + n if n else '')


class Run:
    def __init__(self, folder):
        self.folder = folder
        self.info, self.env = read_info(os.path.join(folder, 'info.txt'))
        self.frames = read_csv(os.path.join(folder, 'frames.csv'))
        self.events = []
        p = os.path.join(folder, 'events.csv')
        if os.path.isfile(p):
            with open(p, encoding='utf-8', errors='replace') as f:
                next(f, None)
                for line in f:
                    t, _, w = line.rstrip('\n').partition(',')
                    try:
                        self.events.append((float(t), w))
                    except ValueError:
                        pass
        self.system = read_jsonl(os.path.join(folder, 'system.jsonl'))
        self.hitches = read_jsonl(os.path.join(folder, 'hitches.jsonl'))
        self.marks = read_jsonl(os.path.join(folder, 'marks.jsonl'))
        # held for 3 seconds the mark stops the recording: that hold is no stutter
        end = [t for t, w in self.events if w == 'stopped player']
        if end and self.marks and end[-1] - 3500 <= self.marks[-1]['t'] <= end[-1]:
            self.marks.pop()
        try:
            self.target = float(self.info.get('target_frame_ms', '33.33').split()[0])
        except ValueError:
            self.target = 33.33
        self.fps_target = 1000.0 / self.target
        self.ncl = 1
        self.cluster_of = {}
        try:
            self.cluster_of = {i: int(c) for i, c in enumerate(self.info.get('cluster_of_cpu', '').split())}
            self.ncl = int(self.info.get('clusters', '1').split()[0])
        except ValueError:
            pass
        names = CLUSTER_NAMES.get(self.ncl, ['cluster%d' % i for i in range(self.ncl)])
        self.cl_names = names + ['cluster%d' % i for i in range(len(names), 6)]
        # frames after the first, with a real interval
        self.fr = [f for f in self.frames if f.get('dt_ms', 0) > 0]
        self.away = away_ms(self.frames) / 1000.0
        self.duration = (self.frames[-1]['t_ms'] - self.frames[0]['t_ms']) / 1000.0 - self.away if len(self.frames) > 1 else 0.0

    def slow(self, f, factor=1.15):
        return f['dt_ms'] > factor * self.target


def away_ms(frames):
    """Time the app spent in the background inside these frames: the first frame after it is flagged B."""
    return sum(b['t_ms'] - a['t_ms'] for a, b in zip(frames, frames[1:]) if b.get('flag') == 'B')


def fps_of(frames):
    if len(frames) < 2:
        return 0.0
    span = frames[-1]['t_ms'] - frames[0]['t_ms'] + frames[0]['dt_ms'] - away_ms(frames)
    return 1000.0 * len(frames) / span if span > 0 else 0.0


def table(rows, head):
    out = ['| ' + ' | '.join(head) + ' |', '|' + '|'.join('---' for _ in head) + '|']
    out += ['| ' + ' | '.join(str(c) for c in r) + ' |' for r in rows]
    return out


# ---------------------------------------------------------------- sections

def section_run(r):
    L = ['# Performance run: %s' % os.path.basename(os.path.normpath(r.folder)), '']
    i = r.info
    for k, label in (('device', 'Device'), ('android', 'Android'), ('soc', 'SoC'), ('versionName', 'App'), ('display', 'Display'),
                     ('started', 'Started'), ('ro.product.model', 'Model')):
        if k in i:
            L.append('- %s: %s' % (label, i[k]))
    for k in ('DES_FPS', 'DES_RES_SCALE', 'DES_DISPLAY_HZ', 'PS3_AA', 'PS3_SHARPEN', 'PS3_ANISO', 'DES_PERF_HINT', 'DES_PIN'):
        if k in r.env:
            L.append('- %s=%s' % (k, r.env[k]))
    L.append('- Target frame time %.1f ms (%.0f fps)' % (r.target, r.fps_target))
    L.append('- %d frames in %.0f s, %.1f fps overall; %d marks, %d hitch records' %
             (len(r.frames), r.duration, fps_of(r.frames), len(r.marks), len(r.hitches)))
    if r.away > 0:
        L.append('- The app was in the background for %.0f s; that time is left out' % r.away)
    stop = [w for _, w in r.events if w.startswith('stopped ')]
    if stop:
        L.append('- Ended by: %s' % stop[-1][8:])
    if r.info.get('cpu_freq_readable', '').strip() in ('none', ''):
        L.append('- CPU clocks: not readable by the app on this system')
    gpu = r.info.get('gpu_files_readable', '')
    L.append('- GPU clock / load: %s' % ('not readable by the app on this system' if 'none' in gpu else gpu.strip()))
    L.append('')
    return L


def section_fps(r):
    L = ['## Frame rate by area', '']
    if not r.fr:
        return L + ['No frames recorded.', '']
    groups = {}
    for f in r.fr:
        groups.setdefault((int(f.get('area', -1)), int(f.get('block', -1))), []).append(f)
    rows = []
    for (a, b), fs in sorted(groups.items(), key=lambda kv: -len(kv[1])):
        if len(fs) < 30:
            continue
        dts = [f['dt_ms'] for f in fs]
        secs = sum(dts) / 1000.0
        over = 100.0 * sum(1 for d in dts if d > 1.5 * r.target) / len(dts)
        rows.append((area_name(a, b), '%.0f' % secs, '%.1f' % (1000.0 * len(dts) / sum(dts)), '%.1f' % pct(dts, 50),
                     '%.1f' % pct(dts, 95), '%.1f' % pct(dts, 99), '%.0f' % max(dts), '%.1f%%' % over,
                     '%.0f' % mean([f['draws'] for f in fs])))
    L += table(rows, ['area,block', 'seconds', 'fps', 'p50 ms', 'p95 ms', 'p99 ms', 'worst ms', '> 1.5x target', 'draws/frame'])
    L.append('')
    # frame-time buckets over the run
    dts = [f['dt_ms'] for f in r.fr]
    t = r.target
    b = [sum(1 for d in dts if d <= 1.15 * t), sum(1 for d in dts if 1.15 * t < d <= 1.5 * t),
         sum(1 for d in dts if 1.5 * t < d <= 3 * t), sum(1 for d in dts if d > 3 * t)]
    n = float(len(dts))
    L.append('Frames on time (up to 1.15x target): %.1f%%; late (to 1.5x): %.1f%%; hitches (to 3x): %.1f%%; stalls (over 3x): %.1f%%.'
             % tuple(100 * x / n for x in b))
    L.append('')
    if 'vbl' in r.fr[0]:
        # the display cadence: how many guest vblanks (120 a second at 60 fps) each presented frame stayed
        n = len(r.fr)
        c = {}
        for f in r.fr:
            k = min(int(f['vbl']), 6)
            c[k] = c.get(k, 0) + 1
        L.append('Guest vblanks between presents (an even cadence is all the same number; mixed numbers are judder): ' + ', '.join(
            '%s%d: %.0f%%' % ('' if k < 6 else '6+ ', k, 100.0 * v / n) for k, v in sorted(c.items())))
        L.append('')
    # the worst 10 s windows
    wins = {}
    for f in r.fr:
        wins.setdefault(int(f['t_ms'] // 10000), []).append(f)
    ws = sorted(((fps_of(v), k, v) for k, v in wins.items() if len(v) > 30))
    if ws:
        L.append('Slowest 10 s windows: ' + '; '.join('%ds: %.1f fps (%s)' % (k * 10, fp, area_name(int(v[len(v) // 2].get('area', -1)), int(v[len(v) // 2].get('block', -1))))
                                                     for fp, k, v in ws[:4]))
        L.append('')
    return L


def thread_story(h):
    th = h.get('threads', [])
    if not th:
        return 'no thread data'
    top = th[0]
    wait = max(th, key=lambda x: x.get('wait_ms', 0))
    win = h.get('window_ms', 0) or 1
    s = '%s ran %.0f of %.0f ms' % (top['name'], top['run_ms'], win)
    if wait.get('wait_ms', 0) > 0.25 * win:
        s += '; %s waited %.0f ms for a core' % (wait['name'], wait['wait_ms'])
    return s


def section_hitches(r, top):
    L = ['## Worst hitches', '']
    if not r.hitches:
        return L + ['No hitch records (no frame over 1.5x the target).', '']
    byf = {int(f['frame']): f for f in r.frames}
    hs = sorted((h for h in r.hitches if h['t'] >= 5000), key=lambda h: -h['dt_ms'])[:top]   # not the game starting
    rows = []
    for h in hs:
        f = byf.get(int(h['frame']), {})
        ctr = []
        for k, lab in (('pso_ms', 'pso'), ('shader_ms', 'shader'), ('texup_ms', 'tex'), ('gpuwait_ms', 'gpu wait'), ('spuwait_ms', 'spu wait')):
            if f.get(k, 0) >= 2.0:
                ctr.append('%s %.0f ms' % (lab, f[k]))
        cl = h.get('cluster_run_ms', [])
        clt = ', '.join('%s %.0f' % (r.cl_names[i], v) for i, v in enumerate(cl) if v >= 1.0) if cl else ''
        rows.append(('%.1f' % (h['t'] / 1000.0), '%.0f' % h['dt_ms'], area_name(h.get('area', -1), h.get('block', -1)),
                     thread_story(h), ', '.join(ctr) or '-', clt or '-', h.get('thermal_status', '-')))
    L += table(rows, ['t s', 'frame ms', 'area,block', 'threads', 'counted in the frame', 'run ms by cluster', 'thermal'])
    L.append('')
    return L


def section_marks(r):
    L = ['## Marks (the player saw a stutter)', '']
    if not r.marks:
        return L + ['None.', '']
    rows = []
    for m in r.marks:
        t = m['t']
        near = [f for f in r.frames if t - 2000 <= f['t_ms'] <= t and f.get('dt_ms', 0) > 0]
        if near:
            worst = max(near, key=lambda f: f['dt_ms'])
            fr = '%.1f fps, worst frame %.0f ms' % (fps_of(near), worst['dt_ms'])
        else:
            fr = 'no frames'
        th = m.get('threads', [])
        rows.append((m['n'], '%.1f' % (t / 1000.0), m.get('src', ''), area_name(m.get('area', -1), m.get('block', -1)),
                     '(%.0f, %.0f, %.0f)' % tuple(m.get('pos', [0, 0, 0])), fr,
                     ', '.join('%s %.0f' % (x['name'], x['run_ms']) for x in th[:3])))
    L += table(rows, ['#', 't s', 'source', 'area,block', 'position', 'the 2 s before', 'busiest threads (run ms)'])
    L.append('')
    return L


# ---------------------------------------------------------------- the analysis

def windows(r):
    """Per system.jsonl sample: its frames' fps and the sample."""
    out = []
    j = 0
    fr = r.frames
    for s in r.system:
        t1 = s['t']
        t0 = t1 - s.get('dt', 500.0)
        while j < len(fr) and fr[j]['t_ms'] < t0:
            j += 1
        k = j
        sub = []
        while k < len(fr) and fr[k]['t_ms'] <= t1:
            sub.append(fr[k])
            k += 1
        if len(sub) >= 3 and s.get('dt', 0) > 0:
            out.append((1000.0 * len(sub) / s['dt'], sub, s))
    return out


def analyse(r):
    """-> list of (score 0-100, name, [evidence])"""
    causes = []
    if len(r.fr) < 60:
        return causes
    slow = [f for f in r.fr if r.slow(f)]
    good = [f for f in r.fr if not r.slow(f)]
    ws = windows(r)
    low = [(fp, sub, s) for fp, sub, s in ws if fp < 0.9 * r.fps_target]
    frac_slow = len(slow) / float(len(r.fr))
    # Where the lost time went: stalls (single frames far over the target) or a steady shortfall. The steady causes
    # are scored by their share of it, the stall causes by the other share.
    stall_cut = max(50.0, 3 * r.target)
    lost_stall = sum(f['dt_ms'] - r.target for f in r.fr if f['dt_ms'] >= stall_cut and f['t_ms'] >= 5000)
    lost_steady = sum(f['dt_ms'] - r.target for f in slow if f['dt_ms'] < stall_cut)
    lost_all = lost_stall + lost_steady
    steady_share = lost_steady / lost_all if lost_all > 0 else 0.5
    stall_share = 1.0 - steady_share
    ev = {}

    # --- CPU bound: one thread (or the chain) saturated in the slow windows
    if low:
        sat = {}
        wait = {}
        cl_tot = [0.0] * 6
        for fp, sub, s in low:
            dt = s.get('dt', 500.0)
            for th in s.get('threads', []):
                sat.setdefault(th['name'], []).append(100.0 * th['cpu_ms'] / dt)
                wait.setdefault(th['name'], []).append(100.0 * th['wait_ms'] / dt)
                for i, v in enumerate(th.get('cl_ms', [])[:6]):
                    cl_tot[i] += v
        hot = sorted(((mean(v), n) for n, v in sat.items() if len(v) >= max(2, len(low) // 3)), reverse=True)[:4]
        e = []
        score = 0
        if hot:
            top_pct, top_name = hot[0]
            e.append('In the %d samples (about a second each) under 90%% of the target rate, the busiest thread, %s, used %.0f%% of a core (next: %s).'
                     % (len(low), top_name, top_pct, ', '.join('%s %.0f%%' % (n, p) for p, n in hot[1:4]) or 'none'))
            score = 25 + min(60, max(0.0, top_pct - 40)) if top_pct >= 70 else 15 + top_pct / 4
            if top_pct >= 90:
                e.append('%s is at the limit of one core: that thread alone sets the frame time.' % top_name)
        cpu_cores = mean([s.get('cpu_cores', 0) for _, _, s in low])
        e.append('The process used %.1f cores on average in those windows.' % cpu_cores)
        ratios = []
        for fp, sub, s in low:
            for c, v in s.get('freq_khz', {}).items():
                mx = s.get('freq_max_khz', {}).get(c, 0)
                if v > 0 and mx > 0 and int(c) in [i for i, k in r.cluster_of.items() if k > 0]:
                    ratios.append(100.0 * v / mx)
        if ratios:
            e.append('The mid and prime cores ran at %.0f%% of their top clock in those windows%s.' % (
                mean(ratios), ': the clocks were not the limit (no throttling, no governor holding them down); the code is' if mean(ratios) >= 90 else ''))
            if mean(ratios) >= 90:
                score += 10
        tot = sum(cl_tot)
        if tot > 0 and r.ncl > 1:
            e.append('Run time by cluster there: ' + ', '.join('%s %.0f%%' % (r.cl_names[i], 100 * cl_tot[i] / tot) for i in range(r.ncl)))
            little = cl_tot[0] / tot
            if little > 0.35:
                score += 10
                e.append('%.0f%% of the run time was on the little cores.' % (100 * little))
        wmax = sorted(((mean(v), n) for n, v in wait.items()), reverse=True)[:2]
        if wmax and wmax[0][0] > 8:
            score += 10
            e.append('%s spent %.0f%% of the time ready to run but without a core (the scheduler, not the thread, was the limit).' % (wmax[0][1], wmax[0][0]))
        if score:
            causes.append((min(95, score) * (0.3 + 0.7 * steady_share), 'CPU-bound: the game threads', e))

    # --- the presenting thread: busy or waiting
    thr = [f for f in slow if f.get('thr_cpu_ms', 0) > 0]
    if thr:
        busy = mean([f['thr_cpu_ms'] / f['dt_ms'] for f in thr])
        ev['present_busy'] = busy

    # --- GPU bound
    gw = [f['gpuwait_ms'] for f in slow]
    gw_good = [f['gpuwait_ms'] for f in good]
    dts = [f['dt_ms'] for f in r.fr]
    draws = [f['draws'] for f in r.fr]
    corr = pearson(draws, dts)
    gshare = mean([f['gpuwait_ms'] / f['dt_ms'] for f in slow]) if slow else 0.0
    e = []
    score = 0
    if slow and gshare > 0.15:
        score += min(60, 100 * gshare)
        e.append('Slow frames spent %.0f%% of their time waiting for the GPU (fences), against %.1f ms on good frames.' % (100 * gshare, mean(gw_good)))
    if corr > 0.3 and slow:
        score += 20 * corr
        e.append('Frame time follows the draw count (correlation %.2f; slow frames average %.0f draws, good ones %.0f).'
                 % (corr, mean([f['draws'] for f in slow]), mean([f['draws'] for f in good]) if good else 0))
    gbusy = []
    for _, _, s in ws:
        g = s.get('gpu', {})
        for k, v in g.items():
            if k in ('gpu_busy_percentage',):
                try:
                    gbusy.append(float(v.split()[0].rstrip('%')))
                except ValueError:
                    pass
    gclk = []
    for _, _, s in low or ws:
        g = s.get('gpu', {})
        try:
            if 'gpuclk' in g and 'max_gpuclk' in g:
                gclk.append(100.0 * float(g['gpuclk']) / float(g['max_gpuclk']))
        except ValueError:
            pass
    if gbusy:
        e.append('GPU busy %.0f%% on average, %.0f%% at the 95th percentile.' % (mean(gbusy), pct(gbusy, 95)))
        if mean(gbusy) > 85:
            score += 30
        elif pct(gbusy, 95) < 50 and slow:
            e.append('The GPU was mostly idle (busy under 50%% for 95%% of the run): the frames are not limited by it.')
            score = max(0, score - 25)
    if gclk:
        e.append('GPU clock %.0f%% of its top on average (lowest %.0f%%).' % (mean(gclk), min(gclk)))
        if min(gclk) < 60 and gbusy and mean(gbusy) > 60:
            score += 15
            e.append('The GPU clock was held low while it was busy.')
    elif 'none' in r.info.get('gpu_files_readable', ''):
        e.append('The system does not let the app read the GPU load, so this rests on the fence waits and the draw counts.')
    if score >= 15:
        causes.append((min(90, score) * (0.3 + 0.7 * steady_share), 'GPU-bound: frames wait for the GPU, or follow the draw count', e))

    # --- thermal
    e = []
    score = 0
    st = [s.get('env', {}).get('thermal_status', -1) for s in r.system]
    st = [x for x in st if x >= 0]
    if st and max(st) >= 1:
        frac = sum(1 for x in st if x >= 1) / float(len(st))
        score += 20 + 15 * max(st) + 30 * frac
        e.append('Thermal status reached %d (0 none, 1 light, 2 moderate, 3 severe) and was above 0 for %.0f%% of the run.' % (max(st), 100 * frac))
    heads = [s.get('env', {}).get('headroom', -1) for s in r.system]
    heads = [x for x in heads if x >= 0]
    if heads and max(heads) >= 0.9:
        score += 15
        e.append('The system reported thermal headroom up to %.2f (1.0 = at the throttling threshold).' % max(heads))
    # a clock cap: scaling_max_freq falling below its first value
    caps = {}
    for s in r.system:
        for c, v in s.get('freq_max_khz', {}).items():
            if v > 0:
                caps.setdefault(c, []).append(v)
    drops = [(c, v[0], min(v)) for c, v in caps.items() if len(v) > 4 and min(v) < 0.93 * max(v)]
    if drops:
        score += 30
        e.append('CPU clock caps came down on cpu%s: ' % ('s ' + ','.join(c for c, _, _ in drops)) +
                 '; '.join('cpu%s %d -> %d MHz' % (c, a // 1000, b // 1000) for c, a, b in drops[:3]))
    # fps at the start against the end, inside the area where most of the run was spent
    areas = {}
    for f in r.fr:
        areas.setdefault((int(f.get('area', -1)), int(f.get('block', -1))), []).append(f)
    big = max(areas.values(), key=len) if areas else []
    if len(big) > 3000:
        q = len(big) // 4
        f0, f1 = fps_of(big[:q]), fps_of(big[-q:])
        if f0 > 0 and f1 < 0.88 * f0:
            score += 10
            e.append('In %s the frame rate fell from %.1f (first quarter of the time there) to %.1f fps (last quarter); this can be the route as well as the heat.'
                     % (area_name(*max(areas, key=lambda k: len(areas[k]))), f0, f1))
    bt = [s.get('env', {}).get('batt_c', -1000) for s in r.system]
    bt = [x for x in bt if x > -100]
    if bt:
        e.append('Battery temperature %.1f -> %.1f C (max %.1f).' % (bt[0], bt[-1], max(bt)))
        if max(bt) >= 42:
            score += 10
    zones = {}
    for s in r.system:
        for z, v in s.get('env', {}).get('zones', {}).items():
            zones.setdefault(z, []).append(v)
    hotz = sorted(((max(v), z) for z, v in zones.items()), reverse=True)[:2]
    if hotz:
        e.append('Hottest readable sensors: ' + ', '.join('%s %.0f C' % (z, v) for v, z in hotz))
        if hotz[0][0] >= 90:
            score += 8
            e.append('A CPU sensor at %.0f C is close to where phones start to cut the clocks (no cut was seen).' % hotz[0][0])
        elif hotz[0][0] > 75:
            score += 12
    if score:
        causes.append((min(95, score) * (0.3 + 0.7 * steady_share), 'Thermal throttling', e))

    # --- clocks lower than the cap while the game is slow (the governor, not heat)
    e = []
    freqs = {}
    for fp, sub, s in low:
        for c, v in s.get('freq_khz', {}).items():
            mx = s.get('freq_max_khz', {}).get(c, 0)
            if v > 0 and mx > 0:
                freqs.setdefault(c, []).append(100.0 * v / mx)
    if freqs:
        lowest = sorted(((mean(v), c) for c, v in freqs.items()))[:3]
        if lowest[0][0] < 70:
            e.append('In the slow windows the cores ran at %s of their allowed top clock (sampled once per 50 ms, so rough).'
                     % ', '.join('cpu%s %.0f%%' % (c, p) for p, c in lowest))
            e.append('The governor kept the clocks down although the frames were late: the performance hint (DES_PERF_HINT) or a pin (DES_PIN) is worth a try.')
            causes.append(((35 + (70 - lowest[0][0]) / 2) * (0.3 + 0.7 * steady_share), 'CPU clocks held below the top', e))

    # --- memory
    e = []
    score = 0
    av = [s.get('mem', {}).get('avail_mb', -1) for s in r.system]
    av = [x for x in av if x >= 0]
    if av and min(av) < 700:
        score += 30 + (700 - min(av)) / 20
        e.append('Available memory fell to %d MB (start %d MB).' % (min(av), av[0]))
    if any(s.get('env', {}).get('lowmem', 0) == 1 for s in r.system):
        score += 30
        e.append('Android flagged low memory.')
    psi = [s.get('mem', {}).get('psi_some10_x100', -1) for s in r.system]
    psi = [x for x in psi if x >= 0]
    if psi and max(psi) >= 500:
        score += 20
        e.append('Memory pressure (PSI some avg10) reached %.1f%%.' % (max(psi) / 100.0))
    hw = [s.get('mem', {}).get('hwm_mb', -1) for s in r.system]
    if hw and hw[-1] > 0:
        e.append('The game used %d MB peak, %d MB at the end.' % (hw[-1], r.system[-1].get('mem', {}).get('rss_mb', 0)))
    if score:
        causes.append((min(90, score) * (0.3 + 0.7 * steady_share), 'Memory pressure', e))

    # --- stalls: single frames far over the target, and what was counted in each
    stall_ms = stall_cut
    stalls = [f for f in r.fr if f['dt_ms'] >= stall_ms and f['t_ms'] >= 5000]   # the first seconds are the game starting
    if stalls:
        why = {}
        for f in stalls:
            best, bv = None, 0.0
            for key, lab in (('pso_ms', 'pipeline builds'), ('shader_ms', 'shader translation'), ('texup_ms', 'texture uploads'),
                             ('texnew_ms', 'texture creation'), ('gpuwait_ms', 'waiting for the GPU')):
                v = f.get(key, 0.0)
                if v > bv:
                    best, bv = lab, v
            if best and bv >= 0.3 * f['dt_ms']:
                why.setdefault(best, []).append(f)
            else:
                why.setdefault('nothing counted (game code or the OS)', []).append(f)
        tot_stall = sum(f['dt_ms'] for f in stalls)
        for lab, fs in sorted(why.items(), key=lambda kv: -sum(f['dt_ms'] for f in kv[1])):
            ms = sum(f['dt_ms'] for f in fs)
            share = 100.0 * len(fs) / len(stalls)
            e = ['%d of %d stalls (frames over %.0f ms) were mostly %s: %.1f s lost in them, worst %.0f ms at %.1f s (%s).'
                 % (len(fs), len(stalls), stall_ms, lab, ms / 1000.0, max(f['dt_ms'] for f in fs),
                    max(fs, key=lambda f: f['dt_ms'])['t_ms'] / 1000.0,
                    area_name(int(max(fs, key=lambda f: f['dt_ms']).get('area', -1)), int(max(fs, key=lambda f: f['dt_ms']).get('block', -1))))]
            sc = (10 + 0.8 * share) * (0.15 + 0.85 * stall_share)
            if lab.startswith('pipeline'):
                e.append('A first visit builds the pipelines the scene needs; the build cache (files/cache) makes the same place smooth on the next run. '
                         'Look at whether the same hitches come back on a second walk of the route.')
            if lab.startswith(('pipeline', 'shader')):
                e.append('Builds on background threads are counted in the frame they end in, so check that the hitch table shows the frame waiting for it.')
            elif lab.startswith('nothing'):
                e.append('Open the hitch table below for the thread that ran in those frames.')
            causes.append((sc, 'Stalls: ' + lab, e))

    # --- the SPU dispatcher's wait is a symptom (it idles while the PPU side computes), not a cause on its own
    if slow and good:
        ds = mean([f.get('spuwait_ms', 0) for f in slow]) - mean([f.get('spuwait_ms', 0) for f in good])
        if ds > 0.25 * r.target:
            causes.append((12 + min(15, 20 * ds / r.target), 'The SPU dispatcher idles more in slow frames (a symptom)',
                           ['It waited %.1f ms more per slow frame than per good frame: the SPU side was ready and the PPU side late, so the limit is upstream of it (the game threads).' % ds]))

    # --- compile hitches that are not a steady shortfall
    if frac_slow < 0.05 and r.hitches:
        causes.append((20 + min(40, 10 * len(r.hitches) / max(1.0, r.duration / 60)), 'Occasional hitches only (the rate is mostly fine)',
                       ['%.1f%% of frames were late; %d hitch records in %.0f s. See the hitch table for what each one was.' % (100 * frac_slow, len(r.hitches), r.duration)]))

    # --- dropped data
    if r.system:
        d = r.system[-1].get('dropped', {})
        if d.get('frames', 0) or d.get('notes', 0):
            causes.append((5, 'Recorder dropped entries', ['The recorder dropped %s frame records and %s notes (its writer fell behind): numbers above are a lower bound.' % (d.get('frames', 0), d.get('notes', 0))]))

    # A run that held its target has no steady cause to rank: only the stalls and hard evidence (a thermal or
    # memory cause scoring 40 or more) stay.
    if frac_slow < 0.04:
        causes = [c for c in causes if not c[1].startswith(('CPU-bound', 'GPU-bound', 'CPU clocks', 'The SPU dispatcher'))
                  and (not c[1].startswith(('Thermal', 'Memory')) or c[0] >= 40)]
    causes.sort(key=lambda c: -c[0])
    return causes


def section_cause(r, causes):
    L = ['## Likely causes, most likely first', '']
    if len(r.fr) < 60:
        return L + ['Too little data to say (under 60 frames).', '']
    slow = [f for f in r.fr if r.slow(f)]
    fs = 100.0 * len(slow) / max(1, len(r.fr))
    if fs < 4.0:
        L.append('The run held its target: %.1f%% of frames missed it by more than 15%%. What is left is the occasional hitch.' % fs)
    else:
        L.append('%.1f%% of frames missed the target by more than 15%%.' % fs)
    L.append('')
    for i, (score, name, ev) in enumerate(causes[:6], 1):
        L.append('%d. **%s** (score %.0f)' % (i, name, score))
        for x in ev:
            L.append('   - ' + x)
    L.append('')
    return L


def section_threads(r):
    L = ['## Busiest threads over the whole run', '', '(threads of one name are added: "spu job" is several threads, so it can pass 100%)', '']
    agg = {}
    n = 0
    for s in r.system:
        dt = s.get('dt', 0)
        if dt <= 0:
            continue
        n += 1
        for th in s.get('threads', []):
            a = agg.setdefault(th['name'], [0.0, 0.0, 0.0, [0.0] * 6])
            a[0] += th['cpu_ms']
            a[1] += th['wait_ms']
            a[2] += dt
            for i, v in enumerate(th.get('cl_ms', [])[:6]):
                a[3][i] += v
    if not agg:
        return L + ['No system samples.', '']
    rows = []
    for name, a in sorted(agg.items(), key=lambda kv: -kv[1][0])[:10]:
        tot = sum(a[3]) or 1.0
        rows.append((name, '%.0f%%' % (100 * a[0] / max(1.0, sum(s.get('dt', 0) for s in r.system))), '%.0f%%' % (100 * a[1] / max(1.0, sum(s.get('dt', 0) for s in r.system))),
                     ', '.join('%s %.0f%%' % (r.cl_names[i], 100 * a[3][i] / tot) for i in range(r.ncl))))
    L += table(rows, ['thread', 'core use', 'waiting for a core', 'run time by cluster'])
    L.append('')
    return L


def report(folder, top=10):
    r = Run(folder)
    causes = analyse(r)
    out = []
    out += section_run(r)
    out += section_cause(r, causes)
    out += section_fps(r)
    out += section_hitches(r, top)
    out += section_marks(r)
    out += section_threads(r)
    return '\n'.join(out) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('run')
    ap.add_argument('-o', '--output')
    ap.add_argument('--top', type=int, default=10)
    a = ap.parse_args(argv)
    if os.path.isfile(a.run) and zipfile.is_zipfile(a.run):
        with tempfile.TemporaryDirectory() as d:
            text = report(unzip_run(a.run, d), a.top)
    else:
        text = report(find_run(a.run), a.top)
    if a.output:
        with open(a.output, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        print('wrote', a.output)
    else:
        sys.stdout.reconfigure(encoding='utf-8')
        sys.stdout.write(text)


if __name__ == '__main__':
    main()
