#!/usr/bin/env python3
"""Checks project/ds_disc.h (NOTES fix 486): is every address in it, for every disc, the counterpart of the US one?

  python3 tools/disc_check.py <folder with us.elf eu.elf asia.elf japan.elf asia104.elf japan104.elf> [ds_disc.h]

The decrypted programs are the user's own (setup makes one per install, game/PS3_GAME/USRDIR/EBOOT.elf); without one of them that disc
is skipped. Needs numpy. Nothing is taken from how the table was made:
  code     the words from the address on are the US ones, but for branch targets and offsets from r2 (at least 24 words, or to the end
           of the function), and as many `bl` in the whole program go to it as in the US one
  return   an address behind a call: the words round it, and the call itself goes to the counterpart of the US target; where the same
           words stand twice in a function, it is as far behind its start as in the US one
  class    a table of virtual functions: every entry is the counterpart of the US entry
  data     as many pointers to it in the program's data as in the US one; the step: its value, 1/30, and the
           same rank among the places with that value
  r2       the three r2 values: as many function descriptors have it as in the US program (the 1.00 discs: about as many)
  anew     functions the earlier compiler of the 1.00 discs wrote otherwise (ANEW): one descriptor, with the r2 it should have; as many
           `bl` as in the US program; for those only called through a table, one of the entries beside it is the counterpart of the US
           one, or it has the same name there; and Asia and Japan, the same source, have the same words. What they do was compared by
           running them (docs/NOTES.md 486)
  shift    r2_early: the loads from r2 in the functions that are the same show it
Prints one line per disc and every address that fails; exit code 1 if there is one."""
import os
import re
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
DISCS = ('us', 'eu', 'asia', 'japan', 'asia104', 'japan104')
CODE = 'list_reserve list_grow filter_ask join_ask list_ask pieces queue_add palette bones consts box sine cosine copy usleep fx_addr fx_own ' \
       'jobs_first pair_sort box_agent obj_break obj_lod obj_boom step_lr'.split()
RETURN = 'pair_lr usleep_lr fx_lr wake_lr room_lr direct_get_lr direct_context_lr direct_handler_lr direct_put_lr'.split()
CLASS = 'filter_table join_table list_table'.split()
SHORT = {'step_lr': 5}      # then it reads its objects through a base with other offsets
OLD = {'asia': 'japan', 'japan': 'asia'}      # the 1.00 discs, and the other one of the two
ANEW = 'pieces palette bones consts box sine cosine copy obj_break obj_lod obj_boom fx_addr fx_own'.split() + ['curve[%d]' % i for i in (1, 2, 3, 5, 6, 7, 10, 11)]
CALLS = {'copy': 0.05}                        # the 1.00 programs copy by hand in some places


class Program:
    def __init__(self, path):
        with open(path, 'rb') as f:
            b = f.read()
        off, n = struct.unpack_from('>Q', b, 32)[0], struct.unpack_from('>H', b, 56)[0]
        self.b, self.seg = b, []
        for i in range(n):
            t, _, o, va, _, fs, ms, _ = struct.unpack_from('>IIQQQQQQ', b, off + 56 * i)
            if t == 1 and fs:
                self.seg.append((va, o, fs))
        va, o, fs = self.seg[0]
        self.va = va
        w = self.w = np.frombuffer(b, '>u4', fs // 4, o).astype(np.uint32)
        op, r2 = w >> 26, (w >> 16 & 31) == 2
        m = w.copy()
        m[op == 18] &= 0xFC000003
        m[r2 & (((op >= 32) & (op <= 55)) | (op == 14) | (op == 15))] &= 0xFFFF0000
        m[r2 & ((op == 58) | (op == 62))] &= 0xFFFF0003
        self.m = m
        li = (w & 0x3FFFFFC).astype(np.int64)
        li = np.where(li & 0x2000000, li - 0x4000000, li)
        self.target = np.where(op == 18, va + 4 * np.arange(len(w)) + li, -1)
        self.calls = self.target[(op == 18) & (w & 3 == 1)]
        words = np.concatenate([np.frombuffer(b, '>u4', s // 4, o_).astype(np.int64) for _, o_, s in self.seg[1:]])
        self.data = words
        self.data_at = np.concatenate([va_ + 4 * np.arange(s // 4, dtype=np.int64) for va_, _, s in self.seg[1:]])

    def word(self, ea):
        for va, o, fs in self.seg:
            if va <= ea < va + fs:
                return struct.unpack_from('>I', self.b, o + ea - va)[0]
        return None

    def i(self, ea):
        return (ea - self.va) // 4


def same_code(us, p, a, b, least=24, most=400):
    """Words that are the same from a / b on; True as well if a function ends (blr, then other code) before `least` of them."""
    i, j = us.i(a), p.i(b)
    if a % 4 or b % 4 or not 0 <= j < len(p.m) - most:
        return False
    d = np.flatnonzero(us.m[i:i + most] != p.m[j:j + most])
    n = int(d[0]) if len(d) else most
    return n >= least or (n > 2 and 0x4E800020 in us.w[i:i + n].tolist())


def places(p, value):
    return p.data_at[p.data == value].tolist()


def text(p, ea):
    b = b''.join(struct.pack('>I', p.word(ea + 4 * i) or 0) for i in range(8)).split(b'\0')[0] if ea else b''
    return b if len(b) > 3 and all(32 <= c < 127 for c in b) else b''


def anew(us, p, a, b, toc_us, toc, other, there, calls):
    """What is wrong with b as the counterpart of a, a function whose machine code differs; other, there: the other 1.00 program."""
    d, e = places(us, a), places(p, b)
    if len(d) != 1 or len(e) != 1:
        return ['descriptors %d, %d' % (len(d), len(e))]
    out = [] if us.word(d[0] + 4) == toc_us and p.word(e[0] + 4) == toc else ['its r2']
    x, y = int((us.calls == a).sum()), int((p.calls == b).sum())
    if abs(x - y) > calls * x:
        out.append('calls %d, %d' % (x, y))
    if not x:
        near = [(s, t) for s in places(us, d[0]) for t in places(p, e[0])]
        ok = lambda f, g: bool(f and g) and us.i(f) in range(len(us.w)) and p.i(g) in range(len(p.w)) and same_code(us, p, f, g, 12)
        if not any(ok(entry(us, us.word(s + k)), entry(p, p.word(t + k))) for s, t in near for k in range(-32, 36, 4) if k) \
                and not any(text(us, us.word(s + 4)) == text(p, p.word(t + 4)) != b'' for s, t in near):     # the script's functions: a name
            out.append('its table')
    if other and not same_code(p, other, b, there, 48):
        out.append('Asia and Japan differ')
    return out


def entry(p, descriptor):
    return p.word(descriptor) if descriptor else None


def check(us, p, U, D, name, other=None, there=None):
    bad, n = [], 0
    get = lambda T, f: T['curve'][int(f[6:-1])] if f.startswith('curve') else T[f]

    def test(field, ok):
        nonlocal n
        n += 1
        if not ok:
            bad.append(field)
    count = lambda q, a: int((q.calls == a).sum())
    pointers = lambda q, a: int((q.data == a).sum())
    flat = [(f, U[f], D[f]) for f in CODE] + [('curve[%d]' % i, a, b) for i, (a, b) in enumerate(zip(U['curve'], D['curve']))]
    absent = [f for f, _, b in flat if not b] + [f for f in RETURN if not D[f]]
    for f, a, b in flat:
        if b and name in OLD and f in ANEW:
            r2 = 'toc_fx' if f.startswith(('fx_', 'curve', 'copy')) else 'toc'
            w = anew(us, p, a, b, U[r2], D[r2], other, there and get(there, f), CALLS.get(f, 0))
            test(f + (' (%s)' % '; '.join(w) if w else ''), not w)
        elif b:
            test(f, same_code(us, p, a, b, SHORT.get(f, 24)))
            x, y = count(us, a), count(p, b)       # an earlier program: a caller more or less is possible
            test(f + ' (calls %d, %d)' % (x, y), x == y or name in OLD and (y > 0) == (x > 0))
    for f in RETURN:
        a, b = U[f], D[f]
        if b:
            i, j = us.i(a), p.i(b)
            home = {'usleep_lr': 'consts', 'fx_lr': 'fx_addr'}.get(f)
            if name in OLD and home in ANEW:       # as far behind the start of its function, but for a few words
                test(f, abs((a - U[home]) - (b - D[home])) <= 0x40)
            else:
                test(f, np.array_equal(us.m[i - 8:i + 8], p.m[j - 8:j + 8]) and (not home or a - U[home] == b - D[home]))
            s, t = int(us.target[i - 1]), int(p.target[j - 1])
            test(f + ' (the call)', us.w[i - 1] == p.w[j - 1] == 0x4E800421 or s >= 0 and t >= 0 and same_code(us, p, s, t, 2))
    for f in CLASS:
        k = 0
        while k < 24:
            x, y = us.word(U[f] + 4 * k), p.word(D[f] + 4 * k)
            x, y = (entry(us, x), entry(p, y)) if x and y else (x, y)
            if not x or us.i(x) < 0 or us.i(x) >= len(us.w):
                break
            test(f + ' entry %d' % k, bool(y) and same_code(us, p, x, y, 6))
            k += 1
        test(f + ' (has entries)', k >= 2)
        test(f + ' (pointers to it)', pointers(us, U[f]) == pointers(p, D[f]) > 0)
    x, y = [[q.word(a + 4 * k) for k in (0, 1)] for q, a in ((us, U['step']), (p, D['step']))]
    test('step (%s)' % ' '.join('%08X' % (v or 0) for v in y), x == y == [0x3D088889, 0])
    test('step (which of them)', x == y and places(us, 0x3D088889).index(U['step']) == places(p, 0x3D088889).index(D['step']))
    for f in ('batch_man', 'batch_count'):
        test(f + ' (pointers %d, %d)' % (pointers(us, U[f]), pointers(p, D[f])), pointers(us, U[f]) == pointers(p, D[f]) > 0)
    for f in ('toc', 'toc_fx', 'toc_3'):
        x, y = pointers(us, U[f]), pointers(p, D[f])
        test(f + ' (functions %d, %d)' % (x, y), y > 20 and abs(x - y) <= (0.08 if name in ('asia', 'japan') else 0.002) * x)
    # the first entries behind r2: every load from r2 at or below -0x7750, in the functions above that are the same but for those
    seen = set()
    for f, a, b in flat:
        if b and same_code(us, p, a, b, 24):
            i, j = us.i(a), p.i(b)
            d = np.flatnonzero(us.m[i:i + 400] != p.m[j:j + 400])
            for x, y in zip(us.w[i:i + (int(d[0]) if len(d) else 400)].tolist(), p.w[j:].tolist()):
                v = (x & 0xFFFF) - 0x10000
                if 32 <= x >> 26 < 56 and x >> 16 & 31 == 2 and -0x8000 <= v <= -0x7750:
                    seen.add((y & 0xFFFF) - 0x10000 - v)
    test('r2_early (seen: %s)' % ' '.join(map(str, sorted(seen))), seen == {D['r2_early']})
    # the job queue ends where the next function begins
    x, y = places(us, U['jobs_end']), places(p, D['jobs_end'])
    test('jobs_end', (len(x) > 0) == (len(y) > 0) and same_code(us, p, U['jobs_end'], D['jobs_end'], 12))
    return n, bad, absent


def table(path):
    with open(path, encoding='utf-8') as f:
        t = f.read()
    body = t[t.index('struct DsDisc {'):]
    names = re.findall(r'(?m)^    u?int32_t +(\w+);', body[:body.index('};')])
    rows = re.findall(r'(?s)    \{   /\* .*?\n(.*?)\n    \},', body[body.index('DS_DISCS[] = {'):])
    out = []
    for r in rows:
        v = [int(x, 0) for x in re.findall(r'-?\b(?:0x[0-9A-F]+|\d+)\b', r)]
        assert len(v) == len(names) + 12, (len(v), len(names))
        d = dict(zip(names, v))
        d['curve'] = v[len(names):]
        out.append(d)
    assert len(out) == len(DISCS)
    return out


def main(argv):
    if not argv:
        sys.exit(__doc__)
    T = table(argv[1] if len(argv) > 1 else os.path.join(HERE, '..', 'project', 'ds_disc.h'))
    us, failed = Program(os.path.join(argv[0], 'us.elf')), False
    for k, D in list(zip(DISCS, T))[1:]:
        path = os.path.join(argv[0], k + '.elf')
        if not os.path.exists(path):
            print(k + ': no program here, skipped')
            continue
        path_2 = os.path.join(argv[0], OLD.get(k, '-') + '.elf')
        other = (Program(path_2), T[DISCS.index(OLD[k])]) if os.path.exists(path_2) else (None, None)
        n, bad, absent = check(us, Program(path), T[0], D, k, *other)
        failed |= bool(bad)
        print('%s: %d checks, %s%s' % (k, n, 'all right' if not bad else 'WRONG: ' + ', '.join(bad),
                                      '; not on this disc: ' + ' '.join(absent) if absent else ''))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
