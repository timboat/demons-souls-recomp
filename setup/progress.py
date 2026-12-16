"""The line protocol between the setup steps and the launcher (setup/steps.py -> DemonsSoulsLauncher.exe, the Linux
installer): one '@@' line per event on stdout, UTF-8, flushed. Everything else on stdout is plain log text.

  @@progress <step> <pct|-1> <text>     pct 0..100, or -1 when the step cannot say how far it is
  @@step <step> start|done|skip <secs>  a step began / ended / was already done (secs: how long it took, 0 for start)
  @@need <what> <text>                  the install cannot go on without the person: image|key|license|confirm|input|disk;
                                        the process then exits with NEED_EXIT (10); running it again with the answer resumes
  @@error <step> <code> <text>          the install failed; the process then exits non-zero
  @@done <state> <text>                 the install ended: installed | partial

<step> is one word (game, decrypt, toolkit, lift, sdk, build, verify, ...). <text> is one line.

Nothing is printed unless DS_PROGRESS=1: every console, Linux and Mac flow stays byte for byte what it was.
The C++ parser (project/launcher/launcher_install.h) reads the same golden vectors as the tests of this one
(mac/tests/progress_vectors.txt): change the protocol in both or in neither.
"""
import os
import re
import sys

PREFIX = '@@'
NEED_EXIT = 10           # exit code of a process that stopped on an @@need
KINDS = ('progress', 'step', 'need', 'error', 'done')
STEP_STATES = ('start', 'done', 'skip')
NEEDS = ('image', 'key', 'license', 'confirm', 'input', 'disk')
BEST = {}   # the highest percent emit() printed per step
MUTED = set()   # kinds emit() swallows: the verify dry run must not end an install that worked with a stray '@@error' / '@@need'
LAST = ['']   # the kind of the last record emit() printed (steps.py: did a step already say '@@error'?)


def enabled():
    return os.environ.get('DS_PROGRESS') == '1'


def _one_line(text):
    """Newlines would end the record early: a text is always one line."""
    return ' '.join(str(text).replace('\r', ' ').replace('\n', ' ').split())


def _word(w):
    w = '_'.join(str(w).split())
    return w or '-'


def format_line(kind, *fields):
    """The text of one record (without the newline). Raises ValueError for an unknown kind or a bad field."""
    if kind == 'progress':
        step, pct, text = fields
        pct = int(pct)
        pct = -1 if pct < 0 else min(pct, 100)
        return f'@@progress {_word(step)} {pct} {_one_line(text)}'.rstrip()
    if kind == 'step':
        step, state, secs = fields
        if state not in STEP_STATES:
            raise ValueError(f'step state {state!r}')
        return f'@@step {_word(step)} {state} {max(0, int(secs))}'
    if kind == 'need':
        what, text = fields
        return f'@@need {_word(what)} {_one_line(text)}'.rstrip()
    if kind == 'error':
        step, code, text = fields
        return f'@@error {_word(step)} {int(code)} {_one_line(text)}'.rstrip()
    if kind == 'done':
        state, text = fields
        return f'@@done {_word(state)} {_one_line(text)}'.rstrip()
    raise ValueError(f'unknown record kind {kind!r}')


def emit(kind, *fields):
    """Print one record when DS_PROGRESS=1 (and nothing at all otherwise). True: it was printed."""
    if not enabled() or kind in MUTED:
        return False
    LAST[0] = kind
    if kind == 'progress':   # the bar never goes backwards: "I do not know" (-1) after a real percent repeats that percent
        step, pct, text = fields
        key = _word(step)
        if int(pct) < 0 and BEST.get(key, 0) > 0:
            fields = (step, BEST[key], text)
        else:
            BEST[key] = max(BEST.get(key, 0), int(pct))
    out = sys.stdout
    try:   # UTF-8 whatever the console's code page; the launcher decodes the pipe as UTF-8
        out.reconfigure(encoding='utf-8')
    except (AttributeError, ValueError):
        pass
    out.write(format_line(kind, *fields) + '\n')
    out.flush()
    return True


def parse(line):
    """One output line -> (kind, a, b, c) with every field a string, kinds as in the golden vectors:
        progress: a=step b=pct c=text     step: a=step b=state c=secs     need: a=what b='' c=text
        error: a=step b=code c=text       done: a=state b='' c=text
    Anything else (not '@@', an unknown kind, a field that does not parse) is ('log', '', '', whole line)."""
    raw = line.rstrip('\r\n')
    log = ('log', '', '', raw)
    if not raw.startswith(PREFIX):
        return log
    parts = raw[2:].split(None, 1)
    if not parts or parts[0] not in KINDS:
        return log
    kind, rest = parts[0], (parts[1] if len(parts) > 1 else '')

    def take(n):   # n whitespace-separated words, then the rest of the line as text
        f = rest.split(None, n)
        return f + [''] * (n + 1 - len(f)) if len(f) < n + 1 else f

    if kind == 'progress':
        step, pct, text = take(2)
        if not step or not _int(pct) or int(pct) < -1 or int(pct) > 100:
            return log
        return ('progress', step, str(int(pct)), text.strip())
    if kind == 'step':
        step, state, secs, _ = take(3)
        if not step or state not in STEP_STATES or not _int(secs) or int(secs) < 0:
            return log
        return ('step', step, state, str(int(secs)))
    if kind == 'need':
        what, text = take(1)
        if not what:
            return log
        return ('need', what, '', text.strip())
    if kind == 'error':
        step, code, text = take(2)
        if not step or not _int(code):
            return log
        return ('error', step, str(int(code)), text.strip())
    state, text = take(1)
    if not state:
        return log
    return ('done', state, '', text.strip())


def _int(s):
    """An optional sign and ASCII digits, nothing else (the C++ parser accepts exactly this)."""
    return re.fullmatch(r'[+-]?[0-9]{1,18}', s) is not None


def split_stream(chunk_iter):
    """Lines from a stream of byte chunks, split on LF, CR and CRLF (ninja redraws its progress with a bare CR).
    Yields decoded text lines without the terminator; empty lines are dropped."""
    buf = b''
    for chunk in chunk_iter:
        buf += chunk
        while True:
            i = min((j for j in (buf.find(b'\n'), buf.find(b'\r')) if j >= 0), default=-1)
            if i < 0:
                break
            line, buf = buf[:i], buf[i + 1:]
            if line:
                yield line.decode('utf-8', 'replace')
    if buf:
        yield buf.decode('utf-8', 'replace')


def load_vectors(path):
    """The golden vectors: ('raw line', (kind, a, b, c)) pairs. Lines starting with '#' and blank lines are skipped."""
    out = []
    with open(path, encoding='utf-8') as f:
        for ln in f:
            ln = ln.rstrip('\n')
            if not ln.strip() or ln.startswith('#'):
                continue
            p = ln.split('\t')
            p += [''] * (5 - len(p))
            out.append((p[0], (p[1], p[2], p[3], p[4])))
    return out


def weighted_percent(weights, step, pct, finished=()):
    """Overall 0..100 for the install: the weights of the finished steps plus the running one's share. weights is
    {step: weight}; pct -1 counts as 0. The launcher's C++ does the same (launcher_install.h)."""
    total = sum(weights.values()) or 1
    done = sum(weights.get(s, 0) for s in finished)
    cur = weights.get(step, 0) * max(0, min(100, pct)) / 100 if step not in finished else 0
    return min(100.0, 100.0 * (done + cur) / total)
