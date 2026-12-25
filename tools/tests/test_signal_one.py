"""SPU_SIGNAL_ONE and SPURS_POP_WFE (NOTES fix 478) with the runtime's own text, on the futex/pthread model of the tree's tools/tests/test_wake_fast.*.

  python tools/tests/test_signal_one.py        both ways of each switch, then faults made on purpose, which have to be found"""
import os, re, shutil, subprocess, sys, tempfile
sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
WT = os.path.dirname(os.path.dirname(HERE)).replace('\\', '/')
TREE = WT + '/deps/ps3recomp'
NEW = TREE
TT = WT + '/tools/tests'
if sys.platform != 'win32':
    raise SystemExit('Windows only (the model of the threads uses its primitives): not run')
CC = shutil.which('clang') or 'C:/Program Files/LLVM/bin/clang.exe'
if not os.path.isfile(CC):
    raise SystemExit('no clang: not run')
LOW = {'creationflags': 0x40}   # lowest priority


def text(p): return open(p, 'rb').read().decode('utf-8').replace('\r\n', '\n')


def cut(t, a, b):
    assert t.count(a) == 1, (a, t.count(a))
    i = t.index(a)
    return t[i:t.index(b, i)]


def build(tmp, name, fault=None, android=True):
    w = text(NEW + '/runtime/spu/spu_workload.c')
    s = text(NEW + '/libs/spurs/cellSpurs.c')
    pop = cut(s, '/* SPURS_POP_WFE (arm64', 's32 _cellSpursLFQueuePushBody(')
    # the arm64 part, with the instructions replaced by the model's functions
    pop = pop.replace('#if defined(__aarch64__) && defined(__linux__)', '#if 1').replace('#include <sys/auxv.h>', '').replace('(getauxval(AT_HWCAP) & (1ul << 2))', '1')
    for a, b in (('__asm__ volatile("ldaxr %w0, [%1]" : "=r"(v) : "r"(wpush) : "memory");', 'v = test_ldaxr(wpush);'), ('__asm__ volatile("wfe" ::: "memory");', 'test_wfe();'),
                 ('__asm__ volatile("clrex" ::: "memory");', ''), ('sched_yield();', 'test_yield();')):
        assert pop.count(a) == 1, a
        pop = pop.replace(a, b)
    pop = pop.replace('Sleep(0);', 'test_yield();').replace('spu_lockline_lock();', 'test_pop_lock();')
    coh = text(TREE + '/runtime/spu/spu_coherency.c')
    rel = '__atomic_store_n(&g_lockline_word, 0, __ATOMIC_RELEASE);'
    files = {
        'pl.inc': cut(text(TREE + '/runtime/platform/win32_compat.c'), '#define PL_BUCKETS 64', '/* ----'),
        'spu_coherency_copy.inc': coh.replace(rel, 'test_lock_held(0); ' + rel).replace('    if (!spu_lockline_xchg1()) return;\n    spu_lockline_lock_slow();\n',
                                                                                     '    if (spu_lockline_xchg1()) spu_lockline_lock_slow();\n    test_lock_held(1);\n'),
        'workload.inc': cut(w, 'static void* ts_grow_table(', '\n}\n') + '\n}\n' + cut(w, 'SPU_THREAD_LOCAL spu_hot_tls g_spu_hot;', '/* Live task threads per taskset')
        + cut(w, '#ifdef _WIN32\nstatic SRWLOCK            s_sig_lock', '/* Thread creation did not accept the job.'),
        'pop.inc': pop,
    }
    assert 'test_lock_held(1)' in files['spu_coherency_copy.inc']
    if fault:
        f, a, b = fault
        assert files[f].count(a) == 1, (a, files[f].count(a))
        files[f] = files[f].replace(a, b)
    files.update({'empty/' + n: '#pragma once\n' for n in ('pthread.h', 'sched.h', 'unistd.h', 'signal.h', 'sys/syscall.h', 'sys/mman.h', 'sys/auxv.h')})
    for n, t in files.items():
        p = os.path.join(tmp, n); os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, 'w', encoding='utf-8', newline='\n').write(t)
    inc = ['-I' + tmp, '-I' + tmp + '/empty', '-I' + TT] + ['-I' + TREE + d for d in ('/include', '/runtime/spu', '/runtime/syscalls', '/runtime/ppu', '/runtime/platform')]
    exe = os.path.join(tmp, name + '.exe')
    for cmd in ([CC, '-w', '-O2', '-std=gnu17', '-D_CRT_SECURE_NO_WARNINGS', '-D_GNU_SOURCE', '-fno-strict-aliasing', '-include', TT + '/test_wake_fast.h', *inc, '-c', HERE + '/test_signal_one.c', '-o', tmp + '/a.o'],
                [CC, '-w', '-O2', '-std=gnu++20', '-D_CRT_SECURE_NO_WARNINGS', *inc, '-c', TT + '/test_wake_fast.cpp', '-o', tmp + '/b.o'],
                [CC, tmp + '/a.o', tmp + '/b.o', '-o', exe, '-lsynchronization']):
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', **LOW)
        if r.returncode: raise SystemExit(r.stdout[-3000:] + r.stderr[-5000:])
    return exe


def run(exe, what, seconds='2', **env):
    e = {k: v for k, v in os.environ.items() if not k.startswith(('SPU', 'PS3', 'DES_'))}
    e.update(env)
    return subprocess.run([exe, what, seconds], capture_output=True, text=True, errors='replace', env=e, timeout=110, **LOW)


bad = 0
with tempfile.TemporaryDirectory() as tmp:
    exe = build(tmp, 'good')
    for what in ('count', 'stress', 'single', 'down'):
        for one, fast in (('0', '1'), ('1', '1'), ('1', '0')):
            r = run(exe, what, SPU_SIGNAL_ONE=one, DES_WAKE_FAST=fast)
            print('---- %s, SPU_SIGNAL_ONE=%s DES_WAKE_FAST=%s: %s' % (what, one, fast, 'ok' if not r.returncode else 'FAILED')); print(r.stdout, end='')
            if r.returncode: bad = 1; print(r.stderr[-1500:])
    for on in ('0', '1'):
        r = run(exe, 'pop', SPURS_POP_WFE=on, DES_WAKE_FAST='1')
        print('---- pop, SPURS_POP_WFE=%s: %s' % (on, 'ok' if not r.returncode else 'FAILED')); print(r.stdout, end='')
        if r.returncode: bad = 1; print(r.stderr[-1500:])
    for what, title, fault in (
            ('stress', 'the watch does not wake', ('workload.inc', '    if (!(v & w->mask) || __atomic_exchange_n(&w->posted, 1u, __ATOMIC_SEQ_CST)) return;\n    if (!', '    if (!(v & w->mask) || __atomic_exchange_n(&w->posted, 1u, __ATOMIC_SEQ_CST)) return;\n    if (0 && !')),
            ('single', 'posted is cleared after the look', ('workload.inc', '            if (spu_taskset_is_down(taskset_ea)) { drained = 1; break; }\n            if (!spu_sig', '            if (spu_taskset_is_down(taskset_ea)) { drained = 1; break; }\n            busy_us(3); __atomic_exchange_n(&w.posted, 0u, __ATOMIC_SEQ_CST);\n            if (!spu_sig')),
            ('down', 'a shutdown does not reach the list', ('workload.inc', '    spu_sig_waiters_post_all();   /* SPU_SIGNAL_ONE;', '    /* SPU_SIGNAL_ONE;'))):
        with tempfile.TemporaryDirectory() as t2:
            exe2 = build(t2, 'fault', fault)
            r = run(exe2, what, SPU_SIGNAL_ONE='1', DES_WAKE_FAST='1')
            found = r.returncode == 1 and 'LOST WAKE' in r.stderr
            print('---- fault on purpose, %s: %s' % (title, 'found' if found else 'NOT FOUND %d %s' % (r.returncode, r.stderr[-300:])))
            bad |= not found
print('all fine' if not bad else 'FAILED')
raise SystemExit(bad)
