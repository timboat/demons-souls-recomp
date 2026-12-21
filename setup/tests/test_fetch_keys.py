"""tools/fetch_keys.py on a slow or stalled connection, and keys put there by hand (docs/NOTES.md fix 334).
A local server and made-up files: nothing is downloaded and there are no keys here.

    python setup/tests/test_fetch_keys.py
"""
import contextlib, gzip, hashlib, http.server, io, os, socket, sys, tempfile, threading, time, unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path[:0] = [os.path.join(ROOT, 'tools'), os.path.join(ROOT, 'setup')]
import fetch_keys   # noqa: E402
import setup        # noqa: E402

BODY = b'0123456789abcdef' * 256   # 4 KB
SHA = hashlib.sha256(BODY).hexdigest()


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, *modes):
        self.modes, self.hits, self.stop = list(modes), 0, threading.Event()
        super().__init__(('127.0.0.1', 0), Handler)
        threading.Thread(target=self.serve_forever, daemon=True).start()
        self.url = 'http://127.0.0.1:%d/key_vault.cpp' % self.server_address[1]

    def close(self):
        self.stop.set()
        self.shutdown()
        self.server_close()

    def handle_error(self, request, client_address):
        pass


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        s = self.server
        mode = s.modes[min(s.hits, len(s.modes) - 1)]
        s.hits += 1
        if mode == 'silent':
            s.stop.wait(30)
            return
        if mode == '404':
            self.send_error(404)
            return
        data = gzip.compress(BODY) if mode == 'gzip' else BODY
        self.send_response(200)
        self.send_header('Content-Length', str(len(data)))
        if mode == 'gzip':
            self.send_header('Content-Encoding', 'gzip')
        self.end_headers()
        if mode == 'trickle':   # about 5 s in all, never 1 s without data
            for i in range(0, len(data), 170):
                self.wfile.write(data[i:i + 170])
                self.wfile.flush()
                time.sleep(0.2)
        elif mode in ('stall', 'cut'):
            self.wfile.write(data[:1000])
            self.wfile.flush()
            if mode == 'stall':
                s.stop.wait(30)
        else:
            self.wfile.write(data)


class Downloads(unittest.TestCase):
    def setUp(self):
        self.env = mock.patch.dict(os.environ, {'no_proxy': '*', 'NO_PROXY': '*'})
        self.env.start()
        logger = mock.patch.object(fetch_keys, 'log')
        self.log = logger.start()

    def tearDown(self):
        mock.patch.stopall()

    def server(self, *modes):
        s = Server(*modes)
        self.addCleanup(s.close)
        return s

    def logged(self):
        return '\n'.join(str(c.args[0]) for c in self.log.call_args_list)

    def test_slow_but_moving_is_not_cut_off(self):
        s = self.server('trickle')
        self.assertEqual(fetch_keys.download(s.url, 1), BODY)
        self.assertEqual(s.hits, 1)
        self.assertIn(' KB', self.logged())   # progress lines

    def test_stall_is_retried(self):
        for first in ('stall', 'silent', 'cut'):
            s = self.server(first, 'ok')
            self.assertEqual(fetch_keys.download(s.url, 1), BODY, first)
            self.assertEqual(s.hits, 2, first)

    def test_dead_server_gives_up_with_a_reason(self):
        s = self.server('silent')
        t = time.monotonic()
        with self.assertRaises(fetch_keys.FetchError) as e:
            fetch_keys.download(s.url, 0.5, tries=2)
        self.assertLess(time.monotonic() - t, 10)
        self.assertEqual(s.hits, 2)
        self.assertIn('timed out', str(e.exception))
        self.assertNotIn('\n', str(e.exception))

    def test_404_is_not_retried(self):
        s = self.server('404')
        with self.assertRaises(fetch_keys.FetchError):
            fetch_keys.download(s.url, 1)
        self.assertEqual(s.hits, 1)

    def test_one_try_has_a_limit(self):
        s = self.server('trickle')
        with mock.patch.object(fetch_keys, 'FILE_LIMIT', 1), self.assertRaises(fetch_keys.FetchError):
            fetch_keys.download(s.url, 1, tries=1)

    def test_gzip(self):
        self.assertEqual(fetch_keys.download(self.server('gzip').url, 1), BODY)

    def test_addresses_alternate_ipv4_first(self):
        six = [(socket.AF_INET6, 1, 6, '', ('::%d' % i, 443, 0, 0)) for i in range(1, 5)]
        four = [(socket.AF_INET, 1, 6, '', ('192.0.2.%d' % i, 443)) for i in range(1, 5)]
        with mock.patch.object(socket, 'getaddrinfo', lambda *a, **k: six + four) as fake:
            with fetch_keys.alternate_families():
                got = socket.getaddrinfo('x', 443)
            self.assertIs(socket.getaddrinfo, fake)
        self.assertEqual(got, [x for p in zip(four, six) for x in p])

    def test_file_put_there_by_hand(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.dict(os.environ, {'DES_KEY_DIR': d}), \
                mock.patch.object(fetch_keys, 'download', side_effect=AssertionError('downloaded')):
            with open(os.path.join(d, 'key_vault.cpp.txt'), 'wb') as f:
                f.write(BODY)
            raw, source = fetch_keys.get_file(None, 'http://x/key_vault.cpp', SHA, 1)
            self.assertEqual(raw, BODY)
            self.assertEqual(os.path.basename(source), 'key_vault.cpp.txt')

    def test_wrong_file_by_hand_is_not_used(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.dict(os.environ, {'DES_KEY_DIR': d}), \
                mock.patch.object(fetch_keys, 'download', return_value=BODY) as down:
            with open(os.path.join(d, 'key_vault.cpp'), 'wb') as f:
                f.write(b'<html>not it</html>')
            self.assertEqual(fetch_keys.get_file(None, 'http://x/key_vault.cpp', SHA, 1)[0], BODY)
            down.assert_called_once()
            with self.assertRaises(fetch_keys.FetchError):   # --source still checks the SHA-256
                fetch_keys.get_file(os.path.join(d, 'key_vault.cpp'), 'http://x/key_vault.cpp', SHA, 1)


class KeyFile(unittest.TestCase):
    def test_non_ascii_source_path(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'keys.txt')
            fetch_keys.write_private(path, fetch_keys.key_file_text([], 'C:/Users/Andr\u00e9/Downloads/key_vault.cpp'))
            self.assertTrue(os.path.getsize(path))


class Setup(unittest.TestCase):
    def fake_tool(self, code, limit=30):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        os.makedirs(os.path.join(d.name, 'tools'))
        with open(os.path.join(d.name, 'tools', 'fetch_keys.py'), 'w') as f:
            f.write(code)
        with mock.patch.object(setup, 'ROOT', d.name), mock.patch.object(setup, 'FETCH_KEYS_LIMIT', limit), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            return setup.run_fetch_keys(), out.getvalue()

    def test_progress_is_shown(self):
        (code, out, err), shown = self.fake_tool(
            'import sys\nprint("  key_vault.cpp: 1.0 KB", file=sys.stderr)\n'
            'print("error: why", file=sys.stderr)\nprint("/k")\nsys.exit(1)\n')
        self.assertEqual((code, out.strip()), (1, '/k'))
        self.assertIn('1.0 KB', shown)
        self.assertNotIn('error: why', shown)
        self.assertEqual(err.strip().splitlines()[-1], 'error: why')

    def test_backstop(self):
        t = time.monotonic()
        (code, _, _), _ = self.fake_tool('import time\ntime.sleep(60)\n', limit=1)
        self.assertNotEqual(code, 0)
        self.assertLess(time.monotonic() - t, 20)

    def test_android_failure_text(self):
        for why, want in (('network', fetch_keys.KEY_VAULT_H_URL), ('tls', 'Wi-Fi'), ('decrypt', 'EBOOT.elf')):
            with mock.patch.object(setup, 'DECRYPT_WHY', why), contextlib.redirect_stdout(io.StringIO()) as out, \
                    contextlib.redirect_stderr(io.StringIO()) as err:
                with self.assertRaises(SystemExit):
                    setup.decrypt_failed_android()
            text = out.getvalue() + err.getvalue()
            self.assertIn(want, text, why)
            self.assertNotIn('using RPCS3', text)
            self.assertNotIn('damaged', text, why)

    def test_android_declined_and_full(self):
        for why, want in (('declined', 'press Enter'), ('disk_space', 'Free some space')):
            with mock.patch.object(setup, 'DECRYPT_WHY', why), contextlib.redirect_stdout(io.StringIO()) as out:
                with self.assertRaises(SystemExit):
                    setup.decrypt_failed_android()
            self.assertIn(want, out.getvalue(), why)
            self.assertNotIn('EBOOT.elf', out.getvalue(), why)


if __name__ == '__main__':
    unittest.main()
