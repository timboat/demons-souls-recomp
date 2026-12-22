"""tools/android_perf_report.py on synthetic run folders (NOTES fix 364).

Each test writes a run folder in the format android/perf_recorder.cpp writes, with one known cause built in, and
checks that the report ranks that cause first and says the numbers behind it.
Run: python3 tools/tests/test_android_perf_report.py
"""
import json
import os
import random
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))
import android_perf_report as R   # noqa: E402

HEAD = ('t_ms,frame,dt_ms,draws,steps,vbl,flipreq,pso_n,pso_ms,shader_n,shader_ms,texup_n,texup_ms,texnew_n,texnew_ms,gpuwait_n,'
        'gpuwait_ms,spuwait_ms,thr_cpu_ms,tid,area,block,x,y,z,flag\n')

INFO = """recorder: perf_recorder.cpp v1
target_frame_ms: 16.67
cpus: 8
cluster_of_cpu: 0 0 0 1 1 1 1 2
clusters: 3 (found by cpu_capacity)
cpu_freq_readable: 0 3 7
gpu_files_readable: none (the system does not let an app read the GPU clock or load)
ro.product.model: Test Thor

[java]
device: AYN Thor
versionName: 0.1

[environment]
DES_FPS=60

[launcher.ini]
"""


def make_run(folder, seconds=120, base_dt=16.7, slow=None, draws_fn=None, thermal=None, mem=None, spike=None, caps=None, seed=1):
    """slow(t_s) -> (dt_ms, extra dict) for a stretch; frames are made one after another."""
    rnd = random.Random(seed)
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, 'info.txt'), 'w') as f:
        f.write(INFO)
    t = 0.0
    frame = 1000
    rows = []
    hitches = []
    while t < seconds * 1000:
        ts = t / 1000.0
        dt = base_dt * (1 + 0.04 * rnd.random())
        ex = {}
        if slow:
            r = slow(ts)
            if r:
                dt, ex = r
        if spike and spike(ts) and rnd.random() < 0.08:
            dt, ex = 80.0, {'pso_ms': 60.0}
        draws = draws_fn(ts) if draws_fn else 450
        t += dt
        frame += 1
        row = dict(t_ms=t, frame=frame, dt_ms=dt, draws=draws, steps=1, vbl=round(dt / 8.33), flipreq=1, pso_n=0, pso_ms=0, shader_n=0, shader_ms=0, texup_n=0,
                   texup_ms=0, texnew_n=0, texnew_ms=0, gpuwait_n=1, gpuwait_ms=1.0, spuwait_ms=0.5, thr_cpu_ms=dt * 0.5,
                   tid=77, area=2 if ts < seconds / 2 else 4, block=0, x=1, y=2, z=3, flag='H' if dt > 25 else '')
        row.update(ex)
        rows.append(row)
        if dt > 25:
            hitches.append({'t': t, 'frame': frame, 'dt_ms': dt, 'target_ms': 16.67, 'area': row['area'], 'block': 0, 'pos': [1, 2, 3],
                            'threads': [{'tid': 5, 'name': 'HighGraphics', 'run_ms': dt * 0.9, 'wait_ms': 1.0, 'state': 'R', 'core': 7},
                                        {'tid': 6, 'name': 'rsx render', 'run_ms': dt * 0.3, 'wait_ms': 0.5, 'state': 'S', 'core': 4}],
                            'window_ms': dt + 40, 'cluster_run_ms': [3.0, 10.0, dt * 0.8], 'thermal_status': 0})
    with open(os.path.join(folder, 'frames.csv'), 'w') as f:
        f.write(HEAD)
        for r in rows:
            f.write('%.2f,%d,%.2f,%d,%d,%d,%d,%d,%.2f,%d,%.2f,%d,%.2f,%d,%.2f,%d,%.2f,%.2f,%.2f,%d,%d,%d,%.1f,%.1f,%.1f,%s\n' % (
                r['t_ms'], r['frame'], r['dt_ms'], r['draws'], r['steps'], r['vbl'], r['flipreq'], r['pso_n'], r['pso_ms'], r['shader_n'], r['shader_ms'],
                r['texup_n'], r['texup_ms'], r['texnew_n'], r['texnew_ms'], r['gpuwait_n'], r['gpuwait_ms'], r['spuwait_ms'],
                r['thr_cpu_ms'], r['tid'], r['area'], r['block'], r['x'], r['y'], r['z'], r['flag']))
    with open(os.path.join(folder, 'events.csv'), 'w') as f:
        f.write('t_ms,what\n1000.00,pos 2,0 1.00 2.00 3.00\n')
    # system samples every 500 ms, from the frames
    sysrows = []
    i = 0
    st = 500.0
    while st <= t:
        sub = []
        while i < len(rows) and rows[i]['t_ms'] <= st:
            sub.append(rows[i]); i += 1
        fps = 1000.0 * len(sub) / 500.0
        slow_w = fps < 0.9 * 60
        sat = 95.0 if (slow_w and not thermal and not mem) else 55.0
        s = {'t': st, 'dt': 500.0,
             'threads': [{'tid': 5, 'name': 'HighGraphics', 'cpu_ms': 5 * sat, 'wait_ms': 5.0, 'state': 'R', 'core': 7, 'cores': 128, 'cl_ms': [0, 20, 5 * sat - 20]},
                         {'tid': 6, 'name': 'rsx render', 'cpu_ms': 150.0, 'wait_ms': 3.0, 'state': 'S', 'core': 4, 'cores': 16, 'cl_ms': [0, 150, 0]},
                         {'tid': 7, 'name': 'spu synth2', 'cpu_ms': 90.0, 'wait_ms': 2.0, 'state': 'S', 'core': 1, 'cores': 3, 'cl_ms': [90, 0, 0]}],
             'cpu_cores': 3.3, 'freq_khz': {'0': 1800000, '3': 2400000, '7': 3000000}, 'freq_max_khz': {'0': 2000000, '3': 2800000, '7': 3200000},
             'gpu': {}, 'mem': {'rss_mb': 5000, 'hwm_mb': 5200, 'avail_mb': 3000, 'psi_some10_x100': 0},
             'env': {'thermal_status': 0, 'headroom': 0.4, 'batt_c': 30.0, 'batt_pct': 90, 'plugged': 2, 'lowmem': 0, 'avail_mb_java': 3000, 'zones': {}},
             'adpf': {'target_ms': 16.67, 'actual_ms': 17.0}, 'dropped': {'frames': 0, 'notes': 0}}
        if thermal:
            th = thermal(st / 1000.0)
            s['env']['thermal_status'] = th[0]
            s['env']['headroom'] = th[1]
            s['env']['batt_c'] = 30 + th[0] * 4
            s['freq_max_khz'] = {'0': 2000000, '3': int(2800000 * th[2]), '7': int(3200000 * th[2])}
            s['freq_khz'] = {'0': 1800000, '3': int(2400000 * th[2]), '7': int(3000000 * th[2])}
        if mem:
            s['mem']['avail_mb'] = mem(st / 1000.0)
        sysrows.append(s)
        st += 500.0
    with open(os.path.join(folder, 'system.jsonl'), 'w') as f:
        for s in sysrows:
            f.write(json.dumps(s) + '\n')
    with open(os.path.join(folder, 'hitches.jsonl'), 'w') as f:
        for h in hitches[:200:3]:
            f.write(json.dumps(h) + '\n')
    with open(os.path.join(folder, 'marks.jsonl'), 'w') as f:
        f.write(json.dumps({'t': 30000.0, 'n': 1, 'src': 'chord', 'frame': 1900, 'area': 2, 'block': 0, 'pos': [-88.3, 59.5, -62.1],
                            'threads': [{'tid': 5, 'name': 'HighGraphics', 'run_ms': 1800.0, 'wait_ms': 20.0, 'state': 'R', 'core': 7}],
                            'window_ms': 2000.0, 'cluster_run_ms': [10.0, 50.0, 1700.0], 'thermal_status': 0}) + '\n')
    return folder


class Report(unittest.TestCase):
    def run_report(self, **kw):
        with tempfile.TemporaryDirectory() as d:
            make_run(os.path.join(d, '20261217-120000'), **kw)
            return R.report(os.path.join(d, '20261217-120000'))

    def first_cause(self, text):
        for line in text.split('\n'):
            if line.startswith('1. **'):
                return line
        return ''

    def test_cpu_bound(self):
        # 40 fps stretches in area 2 with the main thread near 100% of a core
        txt = self.run_report(slow=lambda t: (25.0, {}) if 40 < t < 60 else None)
        self.assertIn('CPU-bound', self.first_cause(txt))
        self.assertIn('HighGraphics', txt)
        self.assertIn('95%', txt)
        self.assertIn('Boletarian Palace', txt)
        self.assertIn('Frame rate by area', txt)

    def test_thermal(self):
        def th(t):
            return (0, 0.3, 1.0) if t < 40 else (2, 1.0, 0.7)
        txt = self.run_report(slow=lambda t: (24.0, {}) if t > 40 else None, thermal=th)
        self.assertIn('Thermal', self.first_cause(txt))
        self.assertIn('clock caps', txt)

    def test_gpu_bound_follows_draws(self):
        def slow(t):
            return (30.0, {'gpuwait_ms': 22.0}) if 40 < t < 70 else None
        txt = self.run_report(slow=slow, draws_fn=lambda t: 900 if 40 < t < 70 else 400)
        self.assertIn('GPU-bound', txt)
        self.assertIn('draw count', txt)

    def test_shader_hitches(self):
        txt = self.run_report(spike=lambda t: True)
        self.assertIn('Stalls: pipeline builds', txt)
        self.assertIn('Worst hitches', txt)
        self.assertIn('pso', txt)

    def test_memory(self):
        txt = self.run_report(slow=lambda t: (22.0, {}) if t > 60 else None, mem=lambda t: 2500 if t < 60 else 300)
        self.assertIn('Memory pressure', txt)

    def test_marks_and_clusters(self):
        txt = self.run_report(spike=lambda t: t > 20)
        self.assertIn('Marks', txt)
        self.assertIn('chord', txt)
        self.assertIn('prime', txt)

    def test_healthy_run_has_no_steady_cause(self):
        txt = self.run_report()
        self.assertIn('held its target', txt)
        self.assertNotIn('CPU-bound', txt)
        self.assertNotIn('GPU-bound', txt)

    def test_truncated_run(self):
        # the app closed mid-line: the report still reads what is there
        with tempfile.TemporaryDirectory() as d:
            f = make_run(os.path.join(d, 'r'), seconds=20)
            with open(os.path.join(f, 'frames.csv'), 'a') as fh:
                fh.write('21000.00,99')
            with open(os.path.join(f, 'system.jsonl'), 'a') as fh:
                fh.write('{"t": 21')
            self.assertIn('Performance run', R.report(f))

    def test_background_is_not_a_hitch(self):
        # 10 s, the app in the background for 300 s, 10 s more: the frame after it is flagged B, without a frame time
        with tempfile.TemporaryDirectory() as d:
            f = make_run(os.path.join(d, 'r'), seconds=20)
            p = os.path.join(f, 'frames.csv')
            with open(p) as fh:
                lines = fh.read().splitlines()
            out, late = lines[:1], False
            for ln in lines[1:]:
                c = ln.split(',')
                if float(c[0]) > 10000:
                    if not late:
                        c[2], c[-1], late = '0.00', 'B', True
                    c[0] = '%.2f' % (float(c[0]) + 300000)
                out.append(','.join(c))
            with open(p, 'w') as fh:
                fh.write('\n'.join(out) + '\n')
            with open(os.path.join(f, 'events.csv'), 'a') as fh:
                fh.write('320000.00,stopped player\n')
            r = R.Run(f)
            self.assertAlmostEqual(r.away, 300, delta=1)
            self.assertAlmostEqual(r.duration, 20, delta=1)
            self.assertGreater(R.fps_of(r.frames), 57)
            txt = R.report(f)
            self.assertIn('in the background for 300 s', txt)
            self.assertIn('Ended by: player', txt)
            self.assertNotIn('Stalls:', txt)

    def test_the_hold_that_stops_is_no_mark(self):
        for at, n in ((32700.0, 0), (36000.0, 1)):      # make_run's one mark is at 30 s
            with tempfile.TemporaryDirectory() as d:
                f = make_run(os.path.join(d, 'r'), seconds=40)
                with open(os.path.join(f, 'events.csv'), 'a') as fh:
                    fh.write('%.2f,stopped player\n' % at)
                self.assertEqual(len(R.Run(f).marks), n)

    def test_shared_zip(self):
        # the zip the app's SHARE RECORDING makes: <run>/<files>, and the game's log; a path in it goes nowhere
        with tempfile.TemporaryDirectory() as d:
            f = make_run(os.path.join(d, '20261217-120000'), seconds=20)
            z = os.path.join(d, 'DemonsSouls-perf-20261217-120000.zip')
            with zipfile.ZipFile(z, 'w') as out:
                for n in os.listdir(f):
                    out.write(os.path.join(f, n), '20261217-120000/' + n)
                out.writestr('20261217-120000/last_run_err.txt', 'log')
                out.writestr('../evil.txt', 'x')
            rep = os.path.join(d, 'sub', 'report.md')
            os.makedirs(os.path.dirname(rep))
            sys.stdout, keep = open(os.devnull, 'w'), sys.stdout
            try:
                R.main([z, '-o', rep])
            finally:
                sys.stdout.close()
                sys.stdout = keep
            with open(rep, encoding='utf-8') as fh:
                self.assertIn('DemonsSouls-perf-20261217-120000', fh.read())
            self.assertFalse(os.path.exists(os.path.join(d, 'evil.txt')))

    def test_find_run_newest(self):
        with tempfile.TemporaryDirectory() as d:
            make_run(os.path.join(d, 'perf', '20261217-100000'), seconds=10)
            make_run(os.path.join(d, 'perf', '20261217-110000'), seconds=10)
            self.assertTrue(R.find_run(d).endswith('110000'))


if __name__ == '__main__':
    unittest.main()
