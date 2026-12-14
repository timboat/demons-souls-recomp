"""Before a build: how much is it going to compile, and is that a big one?

BUILD.bat asks ninja for a dry run (ninja -n: the steps it would run, no compiling) and this module turns that
list into a plain sentence for the person waiting, and a warning when the build is big. The 129 files of
generated game code (port/recompiled/ppu_recomp_NNN.cpp) are about 92% of a full build's CPU time, so they are
counted on their own: an update that changes 3 of them is a few minutes, one that changes them all is the better
part of an hour on a slow PC, and nobody should find that out by watching the progress bar.

The numbers are rough on purpose: measured on one machine (a ppu chunk 40 s of one core, an SPU image 9 s, any other
file half a second) and divided by the cores the build uses. They say "about", never "exactly".

Nothing here runs the build or changes a file; build.py calls it between the CMake step and the real ninja run.
"""
import glob, os, re

CHUNK_SEC = 40.0     # one generated PPU chunk, seconds of one core
SPU_SEC = 24.0       # one lifted SPU image (spu_recomp.c; measured 22-25 s in two ninja logs)
OTHER_SEC = 0.6      # any other object
BIG_MINUTES = 6      # a build that long (or longer) is "a big one"; by time, not by file count: 20 files are 50 s on
                     # 16 cores and 4 minutes on 4
HUGE_SHARE = 0.8     # this share of the generated files or more: nearly the whole game code, say so

STEP = re.compile(r'^\[(\d+)/(\d+)\]\s+(.*)$')
CHUNK = re.compile(r'ppu_recomp_\d+\.(?:cpp|c)\b')


def parse(text):
    """The steps of a ninja -n listing: {'steps': n, 'chunks': n, 'spu': n, 'other': n, 'compiles': n}.
    'steps' counts every [n/N] line (CMake re-runs, links and so on too); 'compiles' only the object files."""
    out = {'steps': 0, 'chunks': 0, 'spu': 0, 'other': 0, 'compiles': 0}
    for line in text.splitlines():
        m = STEP.match(line.strip())
        if not m:
            continue
        what = m.group(3)
        out['steps'] += 1
        if CHUNK.search(what):
            out['chunks'] += 1
            out['compiles'] += 1
        elif re.search(r'Building (?:C|CXX) object', what) or re.search(r'\.(?:obj|o)\b', what):
            out['compiles'] += 1
            if re.search(r'spu_recomp\.c', what):
                out['spu'] += 1
            else:
                out['other'] += 1
    return out


def count_chunks(recomp_dir):
    """How many generated PPU files this game has (the 'of N' of the sentence); 0 when none are there."""
    try:   # numbered chunks only: ppu_recomp_table.cpp is not one (the same rule as CHUNK above)
        return len(glob.glob(os.path.join(recomp_dir, 'ppu_recomp_[0-9]*.cpp'))) or \
            len(glob.glob(os.path.join(recomp_dir, 'ppu_recomp_[0-9]*.c')))
    except OSError:
        return 0


def minutes(plan, jobs):
    """Rough wall-clock minutes: the CPU seconds of every object spread over the cores (one file never runs on
    two, so the longest file is a floor)."""
    cpu = plan['chunks'] * CHUNK_SEC + plan['spu'] * SPU_SEC + plan['other'] * OTHER_SEC
    jobs = max(1, int(jobs or 1))
    sec = max(cpu / jobs, CHUNK_SEC if plan['chunks'] else (SPU_SEC if plan['spu'] else 0.0))
    return sec / 60.0


def span(mins):
    """'under a minute', 'about 4 minutes', 'about 25 minutes', 'about 1 hour 10 minutes'."""
    if mins < 1:
        return 'under a minute'
    m = int(round(mins))
    if m < 5:
        return f'about {m} minute' + ('' if m == 1 else 's')
    if m < 60:
        return f'about {int(round(m / 5.0)) * 5} minutes'
    h, r = divmod(int(round(m / 5.0)) * 5, 60)
    return f'about {h} hour' + ('' if h == 1 else 's') + (f' {r} minutes' if r else '')


def is_big(plan, jobs):
    return minutes(plan, jobs) >= BIG_MINUTES


def message(plan, total_chunks, jobs, first_build=False):
    """The lines to show before the build starts ([] when there is nothing to say: nothing to compile).
    A first build (no program built yet) is expected to be the whole game, so it is told as such, not as a surprise."""
    if not plan['compiles'] and not plan['steps']:
        return []
    mins = minutes(plan, jobs)
    of = f' of {total_chunks}' if total_chunks and plan['chunks'] <= total_chunks else ''
    if not is_big(plan, jobs):
        if not plan['chunks'] and not plan['spu'] and mins < 1:
            return []
        parts = []
        if plan['chunks']:
            parts.append(f"{plan['chunks']}{of} game code file" + ('' if plan['chunks'] == 1 else 's'))
        if plan['spu']:
            parts.append(f"{plan['spu']} SPU file" + ('' if plan['spu'] == 1 else 's'))
        what = ' and '.join(parts) or f"{plan['compiles']} file" + ('' if plan['compiles'] == 1 else 's')
        return [f'  this build compiles {what}: {span(mins)}']
    lines = []
    if first_build:
        lines.append(f'  This is the first build: it compiles the game code ({plan["chunks"]}{of} files), {span(mins)}')
        lines.append(f'  on {jobs} cores (a PC with fewer or slower cores takes longer).')
        lines.append('  It runs once; later updates only compile what changed.')
    else:
        if not plan['chunks']:
            lines.append(f'  BIG BUILD: {plan["spu"] or plan["compiles"]} files have to be compiled.')
        elif total_chunks and plan['chunks'] >= total_chunks * HUGE_SHARE:
            lines.append(f'  BIG BUILD: nearly all of the game code has to be compiled ({plan["chunks"]}{of} files).')
        else:
            lines.append(f'  BIG BUILD: {plan["chunks"]}{of} game code files have to be compiled.')
        lines.append(f'  Expect {span(mins)} on {jobs} cores (a PC with fewer or slower cores takes longer).')
        lines.append('  Most updates are much smaller. This happens when a release changes the generated game code')
        lines.append('  itself (rare), when a build was stopped earlier, or on an install from long ago.')
    lines.append('  You can leave it running. Stopping it is safe: files already compiled are kept and the next')
    lines.append('  BUILD.bat carries on where it stopped. Close other programs to make it faster.')
    return lines


def preview(ninja_text, recomp_dir, jobs, first_build=False):
    """parse + message in one call; returns (plan, lines)."""
    plan = parse(ninja_text)
    return plan, message(plan, count_chunks(recomp_dir), jobs, first_build)
