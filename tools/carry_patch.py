#!/usr/bin/env python3
"""Carries what patches/lifted-code.patch (USA) gained to the patch of another disc (NOTES fix 486).

  python3 tools/carry_patch.py <eu|asia|japan|asia104|japan104> --elfs <folder> --functions <EBOOT.functions.json of the US lift>
      --us-old <port> --us-new <port> --patched <port> --out <port> [--map 001E19F8=001DF0D0 ...] [--begin func_0034E338 ...]

  --elfs      us.elf and <disc>.elf, the decrypted programs
  --us-old    the US lift with what the disc's patch has already: a fresh lift + the lifted-code.patch whose sha256 the first line of
              the disc's patch names
  --us-new    the US lift with today's patch
  --patched   the disc's lift with its patch; it stays as it is
  --out       a new folder: --patched with the additions; then
              tools/mkpatch_lift.py <fresh lift of the disc> <out> patches/lifted-code-<disc>.patch "<first line>"
              (the first line must name the sha256 of today's lifted-code.patch)

A function is edited only if the disc's text of it is the US text line for line; only func_ / loc_ names, 8-digit addresses and offsets
from r2 may differ, and each of those must have one and the same partner in the whole function. The partners are also what the new
lines get. If the two texts part further down than the last edit, the function is refused too, for it is other code that only begins
the same; look at it, and if the edits fit there as well, name it (its US name) with --begin. A function that the text itself does
not name is looked up in the program: by its own code and where it jumps to, by the code round the calls to it, or --map.
Nothing is guessed: what does not fit is listed with "NO" and left out, and the exit code is 1. Those are other code on that disc, and a
hook there needs a look by hand. Afterwards: tools/disc_check.py, a build and a run with the compare switches (docs/NOTES.md, 486).
Needs numpy."""
import argparse
import bisect
import difflib
import json
import os
import re
import shutil
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from disc_check import Program   # noqa: E402

DISC = {'eu': 1, 'asia': 2, 'japan': 3, 'asia104': 4, 'japan104': 5}
TOKEN = re.compile(r'\b(func_|loc_)([0-9A-F]{8})\b|\b(0x)(0?[0-9A-Fa-f]{7})(?![0-9A-Fa-f])')
FROM_R2 = re.compile(r'(ctx->gpr\[2\] \+ (?:\(int64_t\)\()?)(-?(?:0x[0-9A-F]+|\d+))')
OTHER_R2 = re.compile(r'gpr\[2\]\)?\s*(?:-|\+\s*(?!-|\(int64_t\)))\s*(0x[0-9A-Fa-f]+|\d+)')     # as hand-written code has it: gpr[2] - 0x788C
TOC_TEST = re.compile(r'\(uint32_t\)ctx->gpr\[2\]\s*[!=]=\s*\w+|\w+\s*[!=]=\s*\(uint32_t\)ctx->gpr\[2\]')    # r2 itself, compared
NUMBER = re.compile(r'(?<![\w.])(0x[0-9A-Fa-f]{5,6}|[1-9]\d{4,})[uUlL]*(?![\w.])')      # an address that TOKEN does not see
FUNC = re.compile(r'^void (func_[0-9A-F]{8})\(ppu_context\* ctx\) \{')
MARK = '#include <stdint.h>\n'


def read(path):
    with open(path, encoding='latin-1', newline='') as f:
        return f.read()


def write(path, text):
    with open(path, 'w', encoding='latin-1', newline='') as f:
        f.write(text)


def code(line):
    """The line without its comments."""
    if re.match(r'\s*\*( |$|/)', line):
        return ''
    return re.sub(r'/\*.*?(\*/|$)|//.*', '', line).rstrip()


def outside(lines):
    """For each line: does it begin outside of a comment?"""
    out, open_ = [], False
    for l in lines:
        out.append(not open_)
        for m in re.finditer(r'/\*|\*/|//', l):
            if m[0] == '//' and not open_:
                break
            open_ = m[0] == '/*' or open_ and m[0] != '*/'
    return out


def shape(line):
    return FROM_R2.sub(r'\1@', TOKEN.sub(lambda m: (m[1] or '0x') + '@', code(line)))


def functions(text):
    """The lines, and [(name, first line after the function before, its own first line, behind its last)]."""
    lines, out, i, before = text.split('\n'), [], 0, 0
    while i < len(lines):
        m = FUNC.match(lines[i])
        if m:
            j = i
            while lines[j] != '}':
                j += 1
            out.append((m[1], before, i, j + 1))
            before, i = j + 1, j
        i += 1
    return lines, out


def changes(a, b):
    return difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes()


class Places:
    """US address -> address on the disc, by the machine code."""

    def __init__(self, us, disc, function_list, given):
        self.us, self.p, self.known = us, disc, dict(given)
        with open(function_list, encoding='utf-8') as f:
            j = json.load(f)
        n = lambda v: int(v, 16) if isinstance(v, str) else v
        rows = j if isinstance(j, list) else j['functions']
        self.starts = sorted(n(r.get('start', r.get('address', r.get('addr')))) for r in rows)

    def find(self, a, e):
        m = self.us.m[self.us.i(a):self.us.i(e)]
        best = None
        for k in range(min(len(m), 60)):                          # the rarest of the first words
            h = np.flatnonzero(self.p.m == m[k])
            if len(h) and (best is None or len(h) < len(best[1])):
                best = (k, h)
        out = []
        for h in (best[1] if best else ()):
            s = int(h) - best[0]
            if 0 <= s <= len(self.p.m) - len(m) and np.array_equal(self.p.m[s:s + len(m)], m):
                out.append(self.p.va + 4 * s)
        return out

    def copies(self, a, e):
        m = self.us.m[self.us.i(a):self.us.i(e)]
        h = np.flatnonzero(self.us.m[:len(self.us.m) - len(m)] == m[0])
        return [int(i) for i in h if np.array_equal(self.us.m[i:i + len(m)], m)]

    def same_ways(self, a, x, size, there=None):
        """Do all branches out of the function at x (on the disc, or a US copy) go to the counterparts of the US one's at a?"""
        p = there or self.p
        t, s = (P.target[P.i(q):P.i(q) + size // 4] for P, q in ((self.us, a), (p, x)))
        for u, v in dict.fromkeys(zip(t.tolist(), s.tolist())):
            if u >= 0 and not (a <= u < a + size and v - x == u - a) and (u if there else self.get(u)) != v:
                return False
        return True

    def by_calls(self, a):
        got = {}
        for i in np.flatnonzero(self.us.target == a)[:40]:
            for before, behind in ((10, 12), (24, 2), (2, 24), (6, 6)):
                s = self.us.va + 4 * (int(i) - before)
                f = self.find(s, s + 4 * (before + behind))
                if len(f) == 1:
                    got.setdefault(int(self.p.target[self.p.i(f[0]) + before]), []).append(i)
                    break
        return got

    def alike(self, a, e):
        """Has the US program another place that is the same but for one or two words? Then one place on the disc proves little."""
        i, n = self.us.i(a), (e - a) // 4
        m, M = self.us.m[i:i + n], self.us.m
        rare = sorted((len(h), k, h) for k, h in ((k, np.flatnonzero(M == m[k])) for k in range(0, n, max(1, n // 24))))[:3]
        for _, k, h in rare:
            for s in {int(x) - k for x in h[:4000]} - {i}:
                if 0 <= s <= len(M) - n and int((M[s:s + n] != m).sum()) <= 2:
                    return True
        return False

    def with_neighbours(self, a, e, x):
        """The same place also with the code before and behind it, and that much code has no other place like it."""
        for before, behind in ((400, 400), (800, 0), (0, 800)):
            if self.find(a - before, e + behind) == [x - before] and not self.alike(a - before, e + behind):
                return True
        return False

    def get(self, a):
        if a not in self.known:
            k = bisect.bisect_right(self.starts, a)
            e = self.starts[k] if k < len(self.starts) else a + 400
            own = self.find(a, e) if e - a >= 24 else []
            if len(own) > 1:                                      # copies: the one that goes where the US one goes, or the same rank
                self.known[a] = None                              # (a function that calls itself)
                own = [x for x in own if self.same_ways(a, x, e - a)]
                same = [q for q in (self.us.va + 4 * i for i in self.copies(a, e)) if self.same_ways(a, q, e - a, self.us)]
                own = [own[same.index(a)]] if len(same) == len(own) else own
            got = None
            if len(own) == 1:                                     # one place: the calls must not say otherwise
                got = list(self.by_calls(a))
                if got and own[0] not in got or not got and self.alike(a, e) and not self.with_neighbours(a, e, own[0]):
                    own = got if len(got) == 1 else [None, None]
            if len(own) != 1 and None not in own:
                got = list(self.by_calls(a)) if got is None else got
                own = got if len(got) == 1 else [x for x in own if x in got]
            if len(own) != 1 and None not in own:                 # its first words, without a branch at the end
                own = next((f for f in (self.find(a, a + 4 * n) for n in (60, 40, 24)) if len(f) == 1), [])
            self.known[a] = own[0] if len(own) == 1 else None
        return self.known[a]


class Refused(Exception):
    pass


def partners(X, Y):
    """{US name: the disc's name} of two texts that stand line for line."""
    out = {}
    for x, y in zip(X, Y):
        for rx, key in ((TOKEN, ''), (FROM_R2, 'r2 ')):
            for s, r in zip(rx.finditer(code(y)), rx.finditer(code(x))):
                s, r = (s[0], r[0]) if not key else (key + s[2], key + r[2])
                if out.setdefault(s, r) != r:
                    raise Refused('%s is both %s and %s' % (s, out[s], r))
    return out


def carry(line, pairs, places, start, length, whole, common):
    c = code(line)
    if not line.startswith(c):
        raise Refused('a comment in the middle of a new line: ' + line.strip()[:60])

    def name(m):
        if m[0] in pairs:
            return pairs[m[0]]
        a = int(m[2] or m[4], 16)
        if m[1] == 'func_' and places.get(a):
            return 'func_%08X' % places.get(a)
        if m[1] == 'loc_' and whole and start <= a < start + 4 * length:
            return 'loc_%08X' % (a - start + places.get(start))
        raise Refused('no partner for ' + m[0])
    for m in FROM_R2.finditer(c):
        if pairs.get('r2 ' + m[2]) != 'r2 ' + m[2]:
            raise Refused('r2 offset %s stands elsewhere' % m[2])
    for m in OTHER_R2.finditer(c):
        off = '-0x%X' % int(m[1], 0)
        if '+' in m[0] or pairs.get('r2 ' + off) != 'r2 ' + off:
            raise Refused('r2 offset %s: elsewhere, or not in the function\'s own code (NOTES fix 212)' % m[0][7:])
    if 'gpr[2]' in TOC_TEST.sub('', FROM_R2.sub('', c)) and c.strip() not in common:
        raise Refused('r2 used in another way: ' + c.strip()[:60])
    for m in NUMBER.finditer(c):
        if places.us.word(int(m[1], 0) & ~3) is not None and not re.search(r'(?<!\w)%s(?!\w)' % m[1], '\n'.join(common)):
            raise Refused('%s: an address of the program?' % m[1])
    return TOKEN.sub(name, c) + line[len(c):]


def edit(name, old, new, disc, places):
    """old, new: (lines before the function, its lines) of the US text; disc: its lines there. The new lines, and where the texts part."""
    start, Y, X = int(name[5:], 16), old[1], disc
    parts = next((i for i, (x, y) in enumerate(zip(X, Y)) if shape(x) != shape(y)), min(len(X), len(Y)))
    whole = len(X) == len(Y) == parts
    ops = changes(Y, new[1])
    last = max([i2 for op, _, i2, _, _ in ops if op != 'equal'], default=0)
    if not whole and last > parts:
        raise Refused('another text from line %d on, the last edit is at %d' % (parts, last))
    pairs = partners(X[:parts], Y[:parts])
    common = {code(l).strip() for l in Y[:parts]}

    def go(text, a, b):
        free = outside(text)
        for l, out in zip(text[a:b], free[a:b]):
            if out and re.match(r'\s*\*( |$|/)', l) or re.match(r'\s*\*/\s*\S', l):
                raise Refused('code or a comment? ' + l.strip()[:60])
        return [carry(l, pairs, places, start, len(Y), whole, common) for l in text[a:b]]
    body, front = [], []
    for op, i1, i2, j1, j2 in ops:
        body += (X[i1:i2] if i2 < len(Y) else X[i1:]) if op == 'equal' else go(new[1], j1, j2)
    for op, _, _, j1, j2 in changes(old[0], new[0]):
        if op != 'equal':
            if op != 'insert':
                raise Refused('the lines before it are changed, not only added to')
            front += go(new[0], j1, j2)
    return front, body, None if whole else (last, parts)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('disc', choices=DISC)
    for o in ('elfs', 'functions', 'us-old', 'us-new', 'patched', 'out'):
        ap.add_argument('--' + o, required=True)
    ap.add_argument('--map', nargs='*', default=[])
    ap.add_argument('--begin', nargs='*', default=[])
    a = ap.parse_args()
    if os.path.exists(a.out):
        sys.exit(a.out + ' is there already')
    given = {int(x.split('=')[0], 16): int(x.split('=')[1], 16) for x in a.map}
    places = Places(Program(os.path.join(a.elfs, 'us.elf')), Program(os.path.join(a.elfs, a.disc + '.elf')), a.functions, given)
    shutil.copytree(os.path.join(a.patched, 'recompiled'), os.path.join(a.out, 'recompiled'))
    shutil.copytree(os.path.join(a.patched, 'spu'), os.path.join(a.out, 'spu'))
    where, files, done, refused, taken = {}, {}, [], [], {}
    units = [f for f in sorted(os.listdir(os.path.join(a.out, 'recompiled'))) if re.match(r'ppu_recomp_\d+\.cpp$', f)]
    for f in units:
        for m in re.finditer(r'(?m)^void (func_[0-9A-F]{8})\(ppu_context\* ctx\) \{', read(os.path.join(a.out, 'recompiled', f))):
            where[m[1]] = f
    for f in units:
        x, y = (read(os.path.join(p, 'recompiled', f)) for p in (a.us_old, a.us_new))
        if x == y:
            continue
        (Lx, Fx), (Ly, Fy) = functions(x), functions(y)
        if [q[0] for q in Fx] != [q[0] for q in Fy] or Lx[Fx[-1][3]:] != Ly[Fy[-1][3]:]:
            refused.append((f, 'other functions, or a change behind the last one'))
            continue
        for (n, p, d, e), (_, p2, d2, e2) in zip(Fx, Fy):
            if Lx[p:e] == Ly[p2:e2]:
                continue
            try:
                t = places.get(int(n[5:], 16))
                t = t and 'func_%08X' % t
                if t not in where:
                    raise Refused('not the same code on this disc' if not t else t + ' is no function of the lift')
                if taken.setdefault(t, n) != n:
                    raise Refused('%s is the partner of %s already' % (t, taken[t]))
                g = where[t]
                if g not in files:
                    L, F = functions(read(os.path.join(a.out, 'recompiled', g)))
                    files[g] = (L, {q[0]: q for q in F}, [])
                L, F, todo = files[g]
                _, q, s, z = F[t]
                front, body, part = edit(n, (Lx[p:d], Lx[d:e]), (Ly[p2:d2], Ly[d2:e2]), L[s:z], places)
                if part and n not in a.begin:
                    raise Refused('only its first %d lines are the same (the last edit is at %d); see --begin' % (part[1], part[0]))
                if [l for l in front if l.strip() and l in L[q:s]]:
                    raise Refused('declared there already')
                todo.append((s, z, front + body))
                done.append((n, t, 'edits up to line %d; the texts part at %d' % part if part else ''))
            except Refused as r:
                refused.append((n, str(r)))
    for g, (L, _, todo) in files.items():
        for s, z, new in sorted(todo, reverse=True):
            L[s:z] = new
        if todo:
            text = '\n'.join(L)
            write(os.path.join(a.out, 'recompiled', g), text)
            # a declaration stands before one function of a unit; a disc's units can begin elsewhere
            for w in sorted({w for _, _, new in todo for l in new for w in re.findall(r'\b(ds_\w+)\(', code(l))}):
                if not re.search(r'(?m)^(extern|static|void|int)\b.*\b%s\(' % w, text):
                    refused.append((g, w + ' has no declaration in this unit'))
    # what is no unit of functions: the header, the table of functions
    for f in sorted(set(os.listdir(os.path.join(a.us_old, 'recompiled'))) | set(os.listdir(os.path.join(a.us_new, 'recompiled')))):
        if f not in units:
            x, y = (os.path.join(p, 'recompiled', f) for p in (a.us_old, a.us_new))
            if not (os.path.isfile(x) and os.path.isfile(y) and read(x) == read(y)):
                refused.append((f, 'changed, new or gone in the US code: by hand'))
    # SPU images: the same program gives the same text, but for the folder's name
    folders = {d[:8]: d for d in os.listdir(os.path.join(a.patched, 'spu'))}
    for d in sorted(os.listdir(os.path.join(a.us_new, 'spu'))):
        if not os.path.isdir(os.path.join(a.us_new, 'spu', d)):
            x, y = (os.path.join(p, 'spu', d) for p in (a.us_old, a.us_new))
            if not (os.path.isfile(x) and read(x) == read(y)):
                refused.append((d, 'changed or new: by hand'))
            continue
        if d[:8] not in folders or not os.path.isdir(os.path.join(a.us_old, 'spu', d)):
            refused.append((d, 'a new folder: by hand'))
            continue
        for f in sorted(os.listdir(os.path.join(a.us_new, 'spu', d))):
            if not os.path.isfile(os.path.join(a.us_old, 'spu', d, f)):
                refused.append((d, f + ' is new: by hand'))
                continue
            x, y = (read(os.path.join(p, 'spu', d, f)) for p in (a.us_old, a.us_new))
            if x == y:
                continue
            t = folders[d[:8]]
            there = lambda s: s.replace(d, t).replace(d.lower(), t.lower())
            old = set(x.split('\n'))
            main_memory = [m[0] for l in y.split('\n') if l not in old for r in (TOKEN, NUMBER) for m in r.finditer(code(l))
                           for v in [int(m[4] or m[2], 16) if r is TOKEN else int(m[1], 0)] if v >= 0x40000 and places.us.word(v & ~3) is not None]
            if main_memory:
                refused.append((d, f + ': an address in main memory? ' + main_memory[0]))
            elif there(x) == read(os.path.join(a.patched, 'spu', t, f)):
                write(os.path.join(a.out, 'spu', t, f), there(y))
                done.append((d, t, f))
            else:
                refused.append((d, 'another SPU program on this disc'))
    h = os.path.join(a.out, 'recompiled', 'ppu_recomp.h')
    text = read(h)
    if 'DS_DISC' not in text:
        assert text.count(MARK) == 1
        write(h, text.replace(MARK, '/* whose program this is: DS_%s of project/ds_disc.h (PORT PATCH, NOTES fix 486) */\n#define DS_DISC %d\n'
                              % (a.disc.upper(), DISC[a.disc]) + MARK))
    print('%s: %d carried, %d not' % (a.disc, len(done), len(refused)))
    for x in done:
        print('  ok', *x)
    for x in refused:
        print('  NO', *x)
    return 1 if refused else 0


if __name__ == '__main__':
    sys.exit(main())
