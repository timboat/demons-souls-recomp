"""setup/dl.py over several connections (docs/NOTES.md fix 342), against a local HTTP server (no internet): slow, hung and
dropped connections, no range support, a file that changes between two ranges, a resume after a kill.

Run: python -m unittest discover -s setup/tests   (from the repository root), or from setup/tests.
"""
import hashlib, http.server, io, json, os, random, subprocess, sys, tempfile, threading, time, unittest
from contextlib import redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import dl  # noqa: E402
import netcert  # noqa: E402
import progress  # noqa: E402

DATA = random.Random(342).randbytes(4 << 20)
OTHER = random.Random(343).randbytes(4 << 20)
SHA = hashlib.sha256(DATA).hexdigest()
SMALL = dict(MULTI_MIN=1 << 20, PER_CONN=1 << 19, SPLIT_MIN=1 << 17, SLOW=0.5, RETRY_WAIT=0.01)


class Server(http.server.ThreadingHTTPServer):
    """rule(handler, n, start) -> what is special about the n-th request (0, 1, ...): a dict with
    status (an error answer), ranges=False (Range ignored), data, etag, shift (a wrong range), rate (bytes a second), drop (cut the
    connection after so many bytes), hang (after so many bytes nothing more comes)."""
    daemon_threads = True
    request_queue_size = 64

    def __init__(self):
        super().__init__(('127.0.0.1', 0), Handler)
        self.lock = threading.Lock()
        self.closing = threading.Event()
        self.reset()

    def reset(self, rule=None, etag='"v1"'):
        self.rule, self.etag = rule or (lambda h, n, start: {}), etag
        self.hits, self.now, self.most, self.sent = [], 0, 0, 0

    def handle_error(self, request, client_address):
        pass   # the client hangs up on purpose


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        srv = self.server
        rng = self.headers.get('Range')
        start = int(rng[6:].split('-')[0]) if rng else 0
        with srv.lock:
            n = len(srv.hits)
            srv.hits.append(rng)
            srv.now += 1
            srv.most = max(srv.most, srv.now)
        try:
            self.answer(srv, srv.rule(self, n, start), rng, start)
        finally:
            with srv.lock:
                srv.now -= 1

    def answer(self, srv, how, rng, start):
        if how.get('status'):
            self.send_response(how['status'])
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        data, end = how.get('data', DATA), None
        ranges = how.get('ranges', True)
        if rng and ranges:
            last = rng.split('-')[1]
            end = min(int(last) + 1 if last else len(data), len(data))
            if start >= len(data):
                self.send_response(416)
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
            start += how.get('shift', 0)
            body = data[start:end]
            self.send_response(206)
            self.send_header('Content-Range', f'bytes {start}-{start + len(body) - 1}/{len(data)}')
        else:
            body = data
            self.send_response(200)
        if ranges:
            self.send_header('Accept-Ranges', 'bytes')
        etag = how.get('etag', srv.etag)
        if etag:
            self.send_header('ETag', etag)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.flush()
        rate, step, sent, t0 = how.get('rate'), 16384, 0, time.monotonic()
        cut = min(how.get('drop', len(body)), how.get('hang', len(body)))
        while sent < cut:
            b = body[sent:min(cut, sent + step)]
            self.wfile.write(b)
            sent += len(b)
            with srv.lock:
                srv.sent += len(b)
            if rate:
                srv.closing.wait(max(0, t0 + sent / rate - time.monotonic()))
        if 'hang' in how:
            srv.closing.wait(20)
        if 'drop' in how and sent < len(body):
            self.connection.shutdown(2)


class Multi(unittest.TestCase):
    def setUp(self):
        self.srv = Server()
        self.url = f'http://127.0.0.1:{self.srv.server_address[1]}/big.zst'
        self.thread = threading.Thread(target=self.srv.serve_forever, kwargs={'poll_interval': 0.02}, daemon=True)
        self.thread.start()
        self.tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        progress.set_root(self.tmp.name)
        progress._rate.clear()
        progress._state.update(step=None, error=None, cancel=False, cancel_t=0.0)
        self.patches = [mock.patch.dict(os.environ, {'DS_PROGRESS': 'jsonl', 'DS_GUI': '1', 'NO_PROXY': '*', 'no_proxy': '*'}),
                        mock.patch.multiple(dl, **SMALL)]
        for p in self.patches:
            p.start()
        os.environ.pop('DS_DL_CONNECTIONS', None)
        self.dest = os.path.join(self.tmp.name, 'deps', 'big.zst')
        self.part, self.map = self.dest + '.part', self.dest + '.map.part'

    def tearDown(self):
        self.srv.closing.set()
        self.srv.shutdown()
        self.srv.server_close()
        for p in self.patches:
            p.stop()
        progress.set_root(None)
        self.tmp.cleanup()

    def fetch(self, sha=SHA, **k):
        out = io.StringIO()
        try:
            with redirect_stdout(out):
                dl.fetch(self.url, self.dest, sha, 'Big 1.0', 'compiler', **k)
        finally:
            self.ev = [json.loads(l[5:]) for l in out.getvalue().splitlines() if l.startswith('@@DS ')]

    def good(self, data=DATA):
        with open(self.dest, 'rb') as f:
            self.assertEqual(hashlib.sha256(f.read()).hexdigest(), hashlib.sha256(data).hexdigest())
        self.assertEqual(os.listdir(os.path.dirname(self.dest)), ['big.zst'])   # no .part, no map

    def progress_ok(self):
        done = [e['done'] for e in self.ev]
        self.assertEqual({(e['ev'], e['total'], e['name'], e['id']) for e in self.ev}, {('download', len(DATA), 'Big 1.0', 'compiler')})
        self.assertEqual(done, sorted(done))   # never back, never over 100%
        self.assertEqual(done[-1], len(DATA))

    def test_several_connections(self):
        self.srv.reset(lambda h, n, start: {'rate': 1 << 19})
        t = time.monotonic()
        self.fetch()
        took = time.monotonic() - t
        self.good()
        self.progress_ok()
        self.assertIsNone(self.srv.hits[0])       # the first request is a plain one: nothing extra for other servers
        self.assertGreater(self.srv.most, 4)
        self.assertLessEqual(self.srv.most, 9)    # 8, and one the server has not yet seen closed
        self.assertLess(took, 5)                  # 8 s over one connection
        self.assertGreater(len(self.ev), 2)

    def test_the_number_of_connections_can_be_set(self):
        with mock.patch.dict(os.environ, {'DS_DL_CONNECTIONS': '1'}):
            self.fetch()
        self.good()
        self.assertEqual(self.srv.hits, [None])
        for v, n in (('0', 1), ('3', 3), ('99', 8), ('x', 8), ('', 8)):
            with mock.patch.dict(os.environ, {'DS_DL_CONNECTIONS': v}):
                self.assertEqual(dl._connections(), n, v)

    def test_small_file_one_connection(self):
        with mock.patch.object(dl, 'MULTI_MIN', len(DATA) + 1):
            self.fetch()
        self.good()
        self.assertEqual(self.srv.hits, [None])

    def test_no_range_support(self):
        self.srv.reset(lambda h, n, start: {'ranges': False})
        self.fetch()
        self.good()
        self.progress_ok()
        self.assertEqual(self.srv.hits, [None])

    def test_ranges_promised_but_ignored(self):
        self.srv.reset(lambda h, n, start: {'rate': 4 << 20} if n == 0 else {'ranges': False})
        self.fetch()
        self.good()
        self.assertEqual(self.srv.hits.count(None), 2)   # started over in one piece (a late range request may be logged after it)

    def test_wrong_range(self):
        self.srv.reset(lambda h, n, start: {'rate': 4 << 20} if n == 0 else {'shift': 5} if start else {})
        self.fetch()
        self.good()

    def test_nothing_shows_a_change_so_one_connection(self):
        self.srv.reset(etag=None)
        self.fetch(sha=None)
        self.good()
        self.assertEqual(self.srv.hits, [None])

    def test_file_changes_between_two_ranges(self):
        for sha in (hashlib.sha256(OTHER).hexdigest(), None):
            self.srv.reset(lambda h, n, start: {'rate': 4 << 20} if n < 3 else {'data': OTHER, 'etag': '"v2"'})
            self.fetch(sha=sha)
            self.good(OTHER)
            os.remove(self.dest)

    def test_change_without_a_new_etag_is_caught_by_the_checksum(self):
        self.srv.reset(lambda h, n, start: {'data': OTHER} if start else {'rate': 4 << 20} if n == 0 else {})
        self.fetch()
        self.good()
        self.assertEqual(self.srv.hits.count(None), 2)

    def test_bad_checksum(self):
        with self.assertRaises(progress.Failure) as cm:
            self.fetch(sha='0' * 64)
        self.assertEqual(cm.exception.code, 'download_hash')
        self.assertEqual(self.srv.hits.count(None), 2)   # once more in one piece, then it is an error
        self.assertEqual(os.listdir(os.path.dirname(self.dest)), [])

    def test_dropped_connections(self):
        self.srv.reset(lambda h, n, start: {'drop': 100000, 'rate': 8 << 20} if n % 3 else {'rate': 8 << 20})
        self.fetch()
        self.good()
        self.progress_ok()
        self.assertLess(self.srv.sent, 1.5 * len(DATA))   # what came before a cut was kept

    def test_hung_and_slow_connections(self):
        self.srv.reset(lambda h, n, start: {'hang': 50000} if n in (1, 4) else {'rate': 30000} if n in (0, 2) else {'rate': 8 << 20})
        t = time.monotonic()
        self.fetch()
        self.assertLess(time.monotonic() - t, 8)   # the hung ones answer after 20 s, the slow ones would take 17 s or more
        self.good()
        self.progress_ok()

    def test_server_allows_two_connections(self):
        def rule(h, n, start):
            return {'status': 503} if self.srv.now > 2 else {'rate': 8 << 20}
        self.srv.reset(rule)
        self.fetch()
        self.good()
        self.progress_ok()

    def test_server_refuses_every_range(self):
        for code in (403, 416):
            self.srv.reset(lambda h, n, start: {'status': code} if start else {'rate': 16 << 20})
            self.fetch()
            self.good()
            self.assertEqual(self.srv.hits.count(None), 2)
            os.remove(self.dest)

    def test_offline_in_the_middle_keeps_everything(self):
        self.srv.reset(lambda h, n, start: {'drop': 200000} if n < 8 else {'status': 503})
        with mock.patch.object(dl.time, 'sleep', lambda s: None), self.assertRaises(progress.Failure) as cm:
            self.fetch()
        self.assertEqual((cm.exception.code, cm.exception.extra['status']), ('network', 503))
        self.assertFalse(os.path.exists(self.dest))
        got = self.srv.sent
        self.assertGreater(got, 1000000)
        self.srv.reset()
        self.fetch()
        self.good()
        self.progress_ok()
        self.assertGreater(self.ev[0]['done'], 0.6 * got)

    def test_last_try_uses_one_connection(self):
        self.srv.reset(lambda h, n, start: {'status': 503} if n in (0, 1) else {'rate': 16 << 20})
        with mock.patch.object(dl.time, 'sleep', lambda s: None):
            self.fetch()
        self.good()
        self.assertEqual(self.srv.hits, [None] * 3)

    def cancel(self):
        self.srv.reset(lambda h, n, start: {'rate': 150000})
        logs = os.path.join(self.tmp.name, 'logs')
        os.makedirs(logs, exist_ok=True)
        t = threading.Timer(1.0, lambda: open(os.path.join(logs, 'cancel.request'), 'w').close())
        t.start()
        with self.assertRaises(SystemExit) as cm:
            self.fetch()
        t.join()
        self.assertEqual((cm.exception.code, self.ev[-1]['code']), (2, 'cancelled'))
        progress.clear_cancel()
        with open(self.map, encoding='utf-8') as f:
            return json.load(f)

    def test_cancel_then_resume(self):
        m = self.cancel()
        self.assertEqual(os.path.getsize(self.part), len(DATA))
        left = sum(b - a for a, b in m['holes'])
        self.assertTrue(0 < left < len(DATA), m)
        with open(self.part, 'rb') as f:   # outside the holes every byte is right
            p = f.read()
        at = 0
        for a, b in m['holes'] + [[len(DATA), None]]:
            self.assertEqual(p[at:a], DATA[at:a])
            at = b
        self.srv.reset(lambda h, n, start: {'rate': 8 << 20})
        self.fetch()
        self.good()
        self.progress_ok()
        self.assertEqual(self.ev[0]['done'], len(DATA) - left)
        self.assertLess(self.srv.sent, left + len(DATA) // 4)

    def test_resume_with_the_first_range_untouched(self):
        self.cancel()
        with open(self.map, encoding='utf-8') as f:
            m = json.load(f)
        m['holes'] = [[0, 1500000], [2000000, 2500000]]
        with open(self.map, 'w', encoding='utf-8') as f:
            json.dump(m, f)
        with open(self.part, 'wb') as f:
            f.write(bytes(1500000) + DATA[1500000:2000000] + bytes(500000) + DATA[2500000:])
        self.srv.reset(lambda h, n, start: {'rate': 8 << 20})
        self.fetch()
        self.good()
        self.assertEqual(self.ev[0]['done'], len(DATA) - 2000000)
        self.assertEqual(self.srv.hits.count(None), 1)

    def test_resume_when_only_the_check_was_missing(self):
        self.cancel()
        with open(self.map, encoding='utf-8') as f:
            m = json.load(f)
        with open(self.map, 'w', encoding='utf-8') as f:
            json.dump(dict(m, holes=[]), f)
        with open(self.part, 'wb') as f:
            f.write(DATA)
        self.srv.reset()
        self.fetch()
        self.good()
        self.assertEqual(self.srv.hits, [])

    def test_resume_after_the_file_changed(self):
        self.cancel()
        self.srv.reset(lambda h, n, start: {'data': OTHER}, etag='"v2"')
        with mock.patch.object(dl, '_load_map', self.with_sha(hashlib.sha256(OTHER).hexdigest())):
            self.fetch(sha=hashlib.sha256(OTHER).hexdigest())
        self.good(OTHER)

    def with_sha(self, sha):   # the same file name with the checksum moved along: only the ETag tells
        real = dl._load_map

        def load(part, url, want):
            if os.path.isfile(self.map):
                with open(self.map, encoding='utf-8') as f:
                    m = json.load(f)
                with open(self.map, 'w', encoding='utf-8') as f:
                    json.dump(dict(m, sha256=sha), f)
            return real(part, url, want)
        return load

    def test_a_map_of_another_file_or_a_broken_one_is_not_used(self):
        for text in ('{"url": "http://other/", "sha256": null}', '{"holes', '', None):
            m = self.cancel()
            if text is None:   # another pinned version under the same name
                text = json.dumps(dict(m, sha256='1' * 64))
            with open(self.map, 'w', encoding='utf-8') as f:
                f.write(text)
            self.srv.reset()
            self.fetch()
            self.good()
            self.assertEqual(self.ev[0]['done'], 0)
            os.remove(self.dest)

    def test_goes_on_from_a_part_of_one_connection(self):
        os.makedirs(os.path.dirname(self.dest))
        with open(self.part, 'wb') as f:
            f.write(DATA[:1000000])
        self.srv.reset(lambda h, n, start: {'rate': 8 << 20})
        self.fetch()
        self.good()
        self.progress_ok()
        self.assertEqual(self.srv.hits[0], 'bytes=1000000-')
        self.assertGreater(len(self.srv.hits), 2)
        self.assertEqual(self.ev[0]['done'], 1000000)

    def test_a_wrong_old_part_is_replaced(self):
        os.makedirs(os.path.dirname(self.dest))
        with open(self.part, 'wb') as f:
            f.write(OTHER[:1000000])
        self.fetch()
        self.good()

    def test_killed_while_the_part_grew_to_its_full_size(self):
        # Windows writes zeros up to the new size: those are not bytes of the file. No checksum here to catch it.
        for have, first in ((1500000, 1000000), (1000000, 1000000), (700000, 0), (0, 0), (None, 0)):
            self.srv.reset()
            os.makedirs(os.path.dirname(self.dest), exist_ok=True)
            if have is not None:
                with open(self.part, 'wb') as f:
                    f.write(DATA[:first] + bytes(have - first))
            with open(self.map, 'w', encoding='utf-8') as f:
                json.dump({'url': self.url, 'sha256': None, 'size': len(DATA), 'ident': ['"v1"', None],
                           'holes': [[first, len(DATA)]]}, f)
            self.fetch(sha=None)
            self.good()
            self.assertEqual(self.ev[0]['done'], first)
            os.remove(self.dest)

    def test_a_host_that_refuses_for_a_while_does_not_cost_the_part(self):
        left = sum(b - a for a, b in self.cancel()['holes'])
        self.srv.reset(lambda h, n, start: {'status': 403})
        with self.assertRaises(progress.Failure) as cm:
            self.fetch()
        self.assertEqual((cm.exception.code, cm.exception.extra['status']), ('network', 403))
        self.srv.reset()
        self.fetch()
        self.good()
        self.assertEqual(self.ev[0]['done'], len(DATA) - left)

    def test_resume_where_ranges_are_now_refused(self):
        self.cancel()
        self.srv.reset(lambda h, n, start: {'status': 403} if start else {})
        self.fetch()
        self.good()
        self.assertEqual(self.srv.hits.count(None), 1)

    def holes(self):
        try:
            with open(self.map, encoding='utf-8') as f:
                return sum(b - a for a, b in json.load(f)['holes'])
        except (OSError, ValueError):
            return len(DATA)

    def test_resume_after_a_kill(self):
        self.srv.reset(lambda h, n, start: {'rate': 300000})
        code = ('import sys; sys.path.insert(0, sys.argv[1]); import dl, progress; progress.set_root(sys.argv[2])\n'
                f'for k, v in {SMALL!r}.items(): setattr(dl, k, v)\n'
                'dl.fetch(sys.argv[3], sys.argv[4], sys.argv[5])')
        p = subprocess.Popen([sys.executable, '-B', '-c', code, os.path.dirname(HERE), self.tmp.name, self.url, self.dest, SHA],
                             stdout=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
        try:
            end = time.monotonic() + 30
            while self.holes() > len(DATA) // 2 and time.monotonic() < end:
                time.sleep(0.02)
        finally:
            p.kill()
            p.wait()
        self.assertFalse(os.path.exists(self.dest))
        left = self.holes()
        self.assertLessEqual(left, len(DATA) // 2)
        self.srv.reset(lambda h, n, start: {'rate': 8 << 20})
        self.fetch()
        self.good()
        self.progress_ok()
        self.assertEqual(self.ev[0]['done'], len(DATA) - left)

    def test_disk_full(self):
        import errno
        real = dl.open if hasattr(dl, 'open') else open

        class Full:
            def __init__(self, f):
                self.f = f

            def __getattr__(self, k):
                return getattr(self.f, k)

            def write(self, b):
                raise OSError(errno.ENOSPC, 'No space left on device')

        def fake(p, mode='r', *a, **k):
            f = real(p, mode, *a, **k)
            return Full(f) if mode == 'r+b' else f
        with mock.patch.object(dl, 'open', fake, create=True), self.assertRaises(progress.Failure) as cm:
            self.fetch()
        self.assertEqual(cm.exception.code, 'disk_space')

    @unittest.skipUnless(os.name == 'nt', 'Windows downloads the file itself (setup/netcert.py)')
    def test_windows_own_download_drops_the_range(self):
        import ssl, urllib.error
        bad = urllib.error.URLError(ssl.SSLCertVerificationError('CERTIFICATE_VERIFY_FAILED'))
        with mock.patch.object(netcert, '_orig', mock.Mock(side_effect=bad)), mock.patch.object(sys, 'stderr', io.StringIO()):
            with netcert.urlopen(dl._req(self.url, 1000)) as r:
                self.assertEqual((r.status, r.read()), (200, DATA))
                self.assertIsNone(dl._several(r, 0, SHA))


if __name__ == '__main__':
    unittest.main()
