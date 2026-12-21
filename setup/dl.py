"""Downloads for the setup and updates: through <dest>.part, resumed with an HTTP Range request after a cut,
3 tries, checked against a sha256, renamed to <dest> only when complete. Reports "download" events
(setup/progress.py) and stops on the launcher's Cancel.

A big file comes over up to 8 connections when the server supports ranges (docs/NOTES.md fix 342): many hosts limit
the speed of each connection. All of them write into the one <dest>.part; the ranges still missing are listed in
<dest>.map.part, so a stopped run goes on where it was. DS_DL_CONNECTIONS=1 (to 8) sets the number.

  fetch(url, dest, sha256=None, name=None, sid=None, size=None)  -> dest
  fetch_bytes(url, ...)                                          -> bytes (small files: API answers, .sha256)

Errors are progress.Failure: network (with the host), tls, download_hash, disk_space, cancelled.
"""
import hashlib, json, os, re, threading, time, urllib.error, urllib.request

import progress

UA = 'DemonsSoulsRecomp-setup'
CHUNK = 1 << 18
CONNECTIONS = 8          # at most
MULTI_MIN = 8 << 20      # fewer bytes than this left: one connection
PER_CONN = 4 << 20       # one connection for every so many bytes left
SPLIT_MIN = 1 << 20      # a range with fewer bytes left is not split in two
READ_TIMEOUT = 30        # seconds without a byte before a connection is given up (several connections only)
SLOW = 10.0              # seconds without a byte, or left at the present speed / 2: an idle connection takes the range
RETRIES = 4              # failures in a row before one connection gives up
RETRY_WAIT = 1.0         # seconds, doubled with every failure in a row


def _req(url, start=0, end=None):
    h = {'User-Agent': UA}
    if start or end is not None:
        h['Range'] = f'bytes={start}-' + (str(end - 1) if end is not None else '')
    return urllib.request.Request(url, headers=h)


def _connections():
    try:
        return max(1, min(CONNECTIONS, int(os.environ.get('DS_DL_CONNECTIONS', '') or CONNECTIONS)))
    except ValueError:
        return CONNECTIONS


def _fail_for(e, url, name):
    if isinstance(e, progress.Failure):
        return e
    code, extra = progress.classify(e, url)
    host = progress.host_of(url)
    if code == 'internal':
        code = 'network'
    extra.setdefault('host', host)
    what = name or os.path.basename(url)
    if code == 'tls':
        text = f'the secure connection to {host} could not be checked while downloading {what} ({e})'
    elif code == 'disk_space':
        text = f'the disk is full: {what} could not be saved'
    else:
        text = f'could not download {what} from {host} ({e})'
    return progress.Failure(code, text, **extra)


def _sha_file(path, h=None):
    h = h or hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h


# --- several connections ------------------------------------------------------------------------------------------

class _OneConnection(Exception):
    """Ranges cannot be trusted here (ignored, wrong, or the file changed meanwhile): start over with one connection."""


def _content_range(r):
    """(start, total) of a 206 answer, or None."""
    m = re.match(r'bytes (\d+)-\d+/(\d+)$', (r.headers.get('Content-Range') or '').strip())
    return (int(m[1]), int(m[2])) if m else None


def _ident(r):
    """What tells one version of the file on the server from another."""
    tag = r.headers.get('ETag')
    return [tag[2:] if tag and tag.startswith('W/') else tag, r.headers.get('Last-Modified')]


def _map_of(part):
    return part[:-len('.part')] + '.map.part'


def _new_map(part):
    return part[:-len('.part')] + '.map.new.part'   # a map being written


def _discard(part):
    # the .part first: with the map gone, a .part is read as "complete up to its size"
    for p in (part, _map_of(part), _new_map(part)):
        end = time.monotonic() + 5
        while True:
            try:
                os.remove(p)
            except FileNotFoundError:
                pass
            except PermissionError as e:   # an antivirus scan holds it for a moment
                if time.monotonic() < end:
                    time.sleep(0.25)
                    continue
                raise progress.Failure('file_in_use', f'{p} could not be deleted (it is in use: {e})', path=p) from e
            break


def _load_map(part, url, want):
    """The map of an earlier run's .part: {'size', 'ident', 'holes'}, or None (then the .part, if there is one, holds
    the file's first bytes)."""
    path = _map_of(part)
    if not os.path.isfile(path):
        return None
    have = os.path.getsize(part) if os.path.isfile(part) else 0
    try:
        with open(path, encoding='utf-8') as f:
            m = json.load(f)
        size, at = int(m['size']), 0
        holes = [[int(a), int(b)] for a, b in m['holes']]
        for a, b in holes:
            if not at <= a < b <= size:
                raise ValueError('ranges')
            at = b
        if m['url'] != url or m['sha256'] != want:
            raise ValueError('another file')
        ident = list(m['ident'])
        if have != size:
            # stopped before the .part got its full size. Windows fills it with zeros on the way there, so only the
            # bytes before the first hole count: cut the rest off, then it is an ordinary .part
            if have:
                if not holes:
                    raise ValueError('size')
                os.truncate(part, min(have, holes[0][0]))
            os.remove(path)
            return None
    except (OSError, ValueError, KeyError, TypeError):
        _discard(part)
        return None
    return {'size': size, 'ident': ident, 'holes': holes}


class _Range:
    """A missing range: pos moves up as bytes are written, end moves down when another connection takes the rest."""

    def __init__(self, pos, end, patience=None):
        self.pos, self.end, self.owned, self.patience = pos, end, False, patience or SLOW

    def own(self):
        self.owned, self.pos0 = True, self.pos
        self.t0 = self.t = time.monotonic()   # taken at, last byte at
        return self

    def silent(self, now):
        return now - self.t > self.patience

    def slow(self, now):
        age = now - self.t0
        return age > self.patience and (self.end - self.pos) * age > 2 * self.patience * (self.pos - self.pos0)


class _Multi:
    """One file over several connections. The worker threads read and write; run() (the caller's thread) reports the
    progress, saves the map and looks for Cancel."""

    def __init__(self, url, part, want, size, ident, holes, timeout):
        self.url, self.part, self.want, self.size, self.ident = url, part, want, size, ident
        self.ranges = [_Range(a, b) for a, b in holes]
        self.timeout = min(timeout, READ_TIMEOUT)
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.last = self.fatal = None
        self.active = 0

    def left(self):
        return sum(s.end - s.pos for s in self.ranges)

    def save(self):
        with self.lock:
            holes = sorted([s.pos, s.end] for s in self.ranges if s.pos < s.end)
        path, tmp = _map_of(self.part), _new_map(self.part)
        with open(tmp, 'w', encoding='utf-8') as f:
            json.dump({'url': self.url, 'sha256': self.want, 'size': self.size, 'ident': self.ident, 'holes': holes}, f)
        os.replace(tmp, path)

    def take(self):
        """The next range for an idle connection: a free one, half of the biggest, or all of one that hangs or
        crawls."""
        with self.lock:
            self.ranges = [s for s in self.ranges if s.pos < s.end]
            for s in self.ranges:
                if not s.owned:
                    return s.own()
            now = time.monotonic()
            for s in sorted(self.ranges, key=lambda s: s.pos - s.end):
                split = s.end - s.pos >= SPLIT_MIN
                if s.silent(now) or (not split and s.slow(now)):
                    # each time with more patience, so that two connections never take it from each other for ever
                    new = _Range(s.pos, s.end, 2 * s.patience)
                elif split:
                    new = _Range((s.pos + s.end) // 2, s.end)
                else:
                    continue
                s.end = new.pos
                self.ranges.append(new)
                return new.own()
            return None

    def open(self, s):
        r = urllib.request.urlopen(_req(self.url, s.pos, s.end), timeout=self.timeout)
        try:
            if getattr(r, 'status', 200) != 206:
                raise _OneConnection('the server ignored a range request')
            if _content_range(r) != (s.pos, self.size) or _ident(r) != self.ident:
                raise _OneConnection('the file on the server changed, or a wrong range came')
        except BaseException:
            r.close()
            raise
        return r

    def copy(self, r, s):
        """Bytes of r into the range until it is complete (or was taken over)."""
        while not self.stop.is_set():
            b = r.read1(CHUNK)
            with self.lock:
                if self.stop.is_set() or s.pos >= s.end:
                    return
                if not b:
                    raise ConnectionError(f'the connection ended {s.end - s.pos} bytes early')
                b = memoryview(b)[:s.end - s.pos]
                try:
                    self.f.seek(s.pos)
                    while b:
                        n = self.f.write(b)
                        b = b[n:]
                        s.pos += n
                except OSError as e:
                    self.fatal = e
                    self.stop.set()
                    return
                s.t = time.monotonic()
                if s.pos >= s.end:
                    return

    def work(self, s=None, r=None):
        bad, quit_ = 0, False
        try:
            while not self.stop.is_set():
                s = s or self.take()
                if not s:
                    with self.lock:   # a range just being taken over is not in the list for a moment
                        left = self.left()
                    if not left:
                        return
                    self.stop.wait(0.2)   # one of the others may fail or turn out slow
                    continue
                start = s.pos
                try:
                    r = r or self.open(s)
                    with r:
                        self.copy(r, s)
                    bad = 0
                except _OneConnection as e:
                    self.fatal = e
                    self.stop.set()
                    return
                except Exception as e:   # noqa: BLE001 -- the network; other connections may still be fine
                    with self.lock:
                        s.owned = False
                        self.last = e
                        bad = 1 if s.pos - start >= CHUNK else bad + 1
                        quit_ = bad >= RETRIES or (isinstance(e, urllib.error.HTTPError) and self.active > 1)
                        if quit_:   # HTTPError: a server that allows fewer connections; the others go on
                            self.active -= 1
                    if isinstance(e, urllib.error.HTTPError):
                        e.close()
                    if quit_:
                        return
                    self.stop.wait(min(10, RETRY_WAIT * 2 ** (bad - 1)))
                s = r = None
        except Exception as e:   # noqa: BLE001
            self.fatal = e
            self.stop.set()
        finally:
            if not quit_:
                with self.lock:
                    self.active -= 1

    def run(self, r, conns, report):
        """Download what is missing; r is the open answer whose first byte is that of the first range."""
        if not os.path.isfile(self.part):
            open(self.part, 'wb').close()
        self.save()   # before the .part grows: from there on its size says nothing about how much is there
        self.f = open(self.part, 'r+b', buffering=0)
        try:
            self.f.truncate(self.size)
            report(self.size - self.left(), force=True)
            for i in range(conns):
                args = (self.ranges[0].own(), r) if i == 0 else ()
                t = threading.Thread(target=self.work, args=args, daemon=True)
                with self.lock:
                    self.active += 1
                try:
                    t.start()
                except RuntimeError:   # no more threads: the ones that run do it
                    with self.lock:
                        self.active -= 1
                    if i == 0:
                        raise
                    break
            saved = time.monotonic()
            while not self.stop.wait(0.05):
                with self.lock:
                    left, active = self.left(), self.active
                report(self.size - left)
                if not left or not active:
                    break
                if progress.cancelled():
                    self.end()
                    progress.fail('cancelled', 'Stopped: the download goes on from here next time.')
                if time.monotonic() - saved > 1:
                    saved = time.monotonic()
                    try:
                        self.save()
                    except OSError:   # an older map only means more to download again
                        pass
            if self.fatal:
                raise self.fatal
            if self.left():
                raise self.last or ConnectionError('the connections ended early')
        finally:
            self.end()

    def end(self):
        """No write after this. A thread still waiting for the network ends by itself later."""
        self.stop.set()
        with self.lock:
            self.f.close()
        try:
            self.save()
        except OSError:
            pass


def _several(r, start, want):
    """(size, ident) when the rest of this answer may come over several connections, else None."""
    if r.headers.get('Content-Encoding') or not hasattr(r, 'read1'):
        return None
    if getattr(r, 'status', 200) == 206:
        rng = _content_range(r)
        if not rng or rng[0] != start:
            return None
        size = rng[1]
    else:
        n = r.headers.get('Content-Length') or ''
        if start or not n.isdigit() or (r.headers.get('Accept-Ranges') or '').strip().lower() != 'bytes':
            return None
        size = int(n)
    ident = _ident(r)
    if not want and not any(ident):   # nothing would show that the file changed between two ranges
        return None
    return size, ident


def fetch(url, dest, sha256=None, name=None, sid=None, size=None, tries=3, timeout=60):
    """Download url to dest (absolute path). A dest that already has the wanted sha256 is not downloaded again."""
    sid = sid or progress.current_step() or 'download'
    name = name or os.path.basename(dest)
    host = progress.host_of(url)
    want = (sha256 or '').lower() or None
    if want and os.path.isfile(dest) and _sha_file(dest).hexdigest() == want:
        return dest
    os.makedirs(os.path.dirname(dest) or '.', exist_ok=True)
    part = dest + '.part'
    last = None
    conns = _connections()
    old = os.path.isfile(part)   # an earlier run's bytes
    whole = False                # ask for the whole file although there is a .part
    attempt = -1
    while attempt + 1 < tries:
        attempt += 1
        if attempt:
            progress.check_cancel()
            time.sleep(min(10, 2 * attempt))
            if attempt == tries - 1:
                conns = 1   # the last try: one connection (it still fills the ranges that are missing)
        saved = _load_map(part, url, want)
        if saved and saved['holes']:
            have = saved['holes'][0][0]
        else:
            have = os.path.getsize(part) if os.path.isfile(part) else 0
        several = False
        start, whole = 0 if whole else have, False
        if saved and not saved['holes']:   # every byte is there: only the check was missing
            r = None
        else:
            try:
                r = urllib.request.urlopen(_req(url, start), timeout=timeout)
            except urllib.error.HTTPError as e:
                if start and e.code in (400, 403, 405, 416):   # no ranges here, or a .part that is complete or junk
                    last = e         # the .part stays until the whole file really comes: the host may refuse that too
                    conns, whole = 1, True
                    attempt -= 1
                    continue
                if 400 <= e.code < 500 and e.code not in (408, 429):
                    raise _fail_for(e, url, name) from e
                last = e
                continue
            except Exception as e:   # noqa: BLE001 -- classified below
                last = e
                if isinstance(e, OSError) and progress.classify(e)[0] == 'disk_space':
                    raise _fail_for(e, url, name) from e
                continue
        try:
            if r:
                resumed = start > 0 and getattr(r, 'status', 200) == 206
                if have and saved and not resumed:   # the whole file came: nothing to keep
                    _discard(part)
                    saved = None
                if not resumed:
                    have, old = 0, False
                info = _several(r, have, want)
                rng = _content_range(r) if resumed else None
                if (rng and rng[0] != have) or (saved and info != (saved['size'], saved['ident'])):
                    raise _OneConnection('the file on the server changed, or a wrong range came')
                left = sum(b - a for a, b in saved['holes']) if saved else info[0] - have if info else 0
                if saved or (conns > 1 and left >= MULTI_MIN):
                    several = True
                    if not resumed and not saved:
                        _discard(part)

                    def report(done, force=False):
                        progress.download(sid, name, host, done, info[0], force=force)
                    m = _Multi(url, part, want, *info, saved['holes'] if saved else [[have, info[0]]], timeout)
                    m.run(r, max(1, min(conns, left // PER_CONN)), report)
                else:
                    done, total = _one(r, part, have, size, sid, name, host)
                    if total and done < total:
                        last = ConnectionError(f'the connection ended after {done} of {total} bytes')
                        continue
        except SystemExit:
            raise
        except _OneConnection as e:   # at most once: from here on there is one connection and no map
            last = e
            _discard(part)
            conns, old = 1, False
            attempt -= 1
            continue
        except progress.Failure:
            raise
        except Exception as e:   # noqa: BLE001
            last = e
            if isinstance(e, OSError) and progress.classify(e)[0] == 'disk_space':
                raise _fail_for(e, url, name) from e
            continue
        finally:
            if r and not several:   # else its thread closes it (closing it here would wait for that thread's read)
                r.close()
        if want:
            got = _sha_file(part).hexdigest()
            if got != want:
                _discard(part)
                if several or saved or old:   # put together from several answers: once more, in one piece
                    last = ConnectionError('the parts of the download did not fit together')
                    conns, old = 1, False
                    attempt -= 1
                    continue
                raise progress.Failure('download_hash', f'{name} from {host} does not match its checksum '
                                       f'(got {got}); it was deleted', host=host)
        progress.replace_retry(part, dest)
        for p in (_map_of(part), _new_map(part)):
            try:
                os.remove(p)
            except OSError:
                pass
        return dest
    raise _fail_for(last or ConnectionError('no answer'), url, name)


def _one(r, part, have, size, sid, name, host):
    """The rest of the file over one connection, after the `have` bytes of the .part. (done, total)"""
    total = r.headers.get('Content-Length')
    total = int(total) + have if total and total.isdigit() else size
    done = have
    with open(part, 'ab' if have else 'wb') as f:
        progress.download(sid, name, host, done, total, force=True)
        while True:
            if progress.cancelled():
                f.flush()
                progress.fail('cancelled', 'Stopped: the download goes on from here next time.')
            b = r.read(CHUNK)
            if not b:
                break
            f.write(b)
            done += len(b)
            progress.download(sid, name, host, done, total)
    progress.download(sid, name, host, done, total or done, force=True)
    return done, total


def fetch_bytes(url, sha256=None, name=None, timeout=60, headers=None, tries=3):
    """A small download into memory (an API answer, a .sha256 file), 3 tries; Failure as fetch()."""
    last = None
    for attempt in range(tries):
        if attempt:
            progress.check_cancel()
            time.sleep(min(10, 2 * attempt))
        try:
            req = urllib.request.Request(url, headers=dict({'User-Agent': UA}, **(headers or {})))
            with urllib.request.urlopen(req, timeout=timeout) as r:
                data = r.read()
        except urllib.error.HTTPError as e:
            if 400 <= e.code < 500 and e.code not in (408, 429):
                raise _fail_for(e, url, name) from e
            last = e
            continue
        except Exception as e:   # noqa: BLE001
            last = e
            continue
        if sha256 and hashlib.sha256(data).hexdigest() != sha256.lower():
            raise progress.Failure('download_hash', f'{name or url} does not match its checksum',
                                   host=progress.host_of(url))
        return data
    raise _fail_for(last or ConnectionError('no answer'), url, name)
