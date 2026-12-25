"""SPURS_WAKE_ONE: the tree's own scheduler and coordinator tests against cellSpurs.c (NOTES fix 478), with the switch off and on, and a count
of the wakes while no workload is registered (what the game does). Windows primitives, the real cellSpurs.c, made-up policy modules.

  python tools/tests/test_spurs_wake_one.py"""
import os, shutil, subprocess, sys, tempfile
sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE)).replace('\\', '/') + '/deps/ps3recomp'
SRC = TREE + '/libs/spurs/cellSpurs.c'
if sys.platform != 'win32':
    raise SystemExit('Windows only (the model of the threads uses its primitives): not run')
CC = shutil.which('clang') or 'C:/Program Files/LLVM/bin/clang.exe'
if not os.path.isfile(CC):
    raise SystemExit('no clang: not run')
LOW = {'creationflags': 0x40}   # lowest priority
SHIM = '''#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <timeapi.h>
#include <stdio.h>
#include <stdlib.h>
/* how often a thread came back from a sleep on a condition variable: [0] the workers (no time limit), [1] the coordinator */
static volatile LONG g_back[2];
static BOOL counted_sleep(PCONDITION_VARIABLE c, PSRWLOCK l, DWORD ms, ULONG f) { BOOL r = SleepConditionVariableSRW(c, l, ms, f); InterlockedIncrement(&g_back[ms != INFINITE]); return r; }
#define SleepConditionVariableSRW counted_sleep
typedef HANDLE pthread_t;
typedef struct { void* (*f)(void*); void* p; } pstart;
static DWORD WINAPI pmain(LPVOID v) { pstart s = *(pstart*)v; free(v); s.f(s.p); return 0; }
static int pthread_create(pthread_t* t, void* a, void* (*f)(void*), void* p) { pstart* s = malloc(sizeof *s); (void)a; s->f = f; s->p = p; *t = CreateThread(NULL, 1u << 22, pmain, s, 0, NULL); return !*t; }
static int pthread_join(pthread_t t, void** r) { (void)r; WaitForSingleObject(t, INFINITE); return !CloseHandle(t); }
'''
COUNT = '''
static LONG64 us(void) { LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); return q.QuadPart * 1000000 / f.QuadPart; }
static atomic_uint once_seen; static LONG64 once_at;
static void once_policy(spu_context* c) { once_at = us(); atomic_store(&once_seen, 1); finish(c); }
int main(void)
{
    vm_base = calloc(1, ppu_vm_size);
    timeBeginPeriod(1);
    assert(cellSpursInitialize((CellSpurs*)0x1000, 5, 0, 0, 0) == 0);
    Sleep(100); g_back[0] = g_back[1] = 0;
    LONG64 t = us();
    int commits = 0;
    while (us() - t < 2000000) { extern void (*g_spu_line_commit_hook)(uint32_t); g_spu_line_commit_hook(0x1000); commits++; Sleep(2); }
    double s = (us() - t) / 1e6;
    fprintf(stdout, "no workload, 5 workers, %.0f commits/s: workers came back %.0f times/s, the coordinator %.0f\\n", commits / s, g_back[0] / s, g_back[1] / s);
    register_pm(0x9000, 0x11, once_policy, 77);
    double sum = 0, top = 0;
    for (int i = 0; i < 200; i++) {
        atomic_store(&once_seen, 0); Sleep(3); t = us();
        assert(cellSpursAddWorkload((CellSpurs*)0x1000, (u32*)0x8000, (void*)0x9000, 16, 0, NULL, 1, 1) == 0);
        wait_for(&once_seen, 1, "a workload registered while the coordinator slept");
        const double d = (double)(once_at - t); sum += d; if (d > top) top = d;
        while (cellSpursRemoveWorkload((CellSpurs*)0x1000, vm_read32(0x8000))) Sleep(0);
    }
    fprintf(stdout, "from cellSpursAddWorkload to the policy module's first line, 200 times: mean %.0f us, longest %.0f us\\n", sum / 200, top);
    assert(top < 500000);
    /* a request raised by an SPU while the workload is idle: the commit has to reach the coordinator */
    t = us(); finalize(0x1000); fprintf(stdout, "stop and join: %.1f ms\\n", (us() - t) / 1e3); assert(us() - t < 500000);
    for (int i = 0; i < 100; i++) { assert(cellSpursInitialize((CellSpurs*)0x1000, 5, 0, 0, 0) == 0); if (i & 1) Sleep(1); finalize(0x1000); }
    puts("100 starts and stops: fine");
    return 0;
}
'''


STUBS = '''unsigned char ppu_pgcls[1 << 20];
int sys_event_queue_push_by_id(void) { return 0; }
int lv2_spu_receive_event(void) { return 0; }
int ps3_hot_cores_reserved(void) { return 0; }
void ydkj_wake_all_event_flags(void) { }
unsigned long long spurs_pm_build_context(void) { return 0; }
'''


def build(tmp, name, text):
    c = os.path.join(tmp, name + '.c')
    open(c, 'w', newline='\n').write(text)
    open(os.path.join(tmp, 'shim.h'), 'w', newline='\n').write(SHIM)
    units = ['spu_channels', 'spu_drain', 'spu_lockstep', 'spu_coherency', 'spu_workload', 'spurs_policy', 'spurs_job', 'spu_tsp_weak', 'spu_vm_pagemap',
             'spurs_policy_blob_weak', 'spu_interp']
    exe = os.path.join(tmp, name + '.exe')
    inc = ['-I' + TREE + d for d in ('/include', '/runtime/spu', '/runtime/platform', '/libs/spurs', '/runtime/ppu', '/tests')]
    r = subprocess.run([CC, '-w', '-std=gnu17', '-O1', '-UNDEBUG', '-D_CRT_SECURE_NO_WARNINGS', '-mcx16', '-mssse3', '-msse4.1', *inc, '-include', os.path.join(tmp, 'shim.h'), '-c', c, '-o', c + '.o'], capture_output=True, text=True, **LOW)
    if r.returncode: raise SystemExit(r.stderr[-4000:])
    objs = [c + '.o']
    open(os.path.join(tmp, 'stubs.c'), 'w', newline='\n').write(STUBS)
    for u in units + ['spurs_taskset', 'stubs']:
        src = os.path.join(tmp, 'stubs.c') if u == 'stubs' else TREE + ('/libs/spurs/' if u == 'spurs_taskset' else '/runtime/spu/') + u + '.c'
        o = os.path.join(tmp, u + '.o')
        if not os.path.exists(o):
            r = subprocess.run([CC, '-w', '-std=gnu17', '-O1', '-D_CRT_SECURE_NO_WARNINGS', '-mssse3', '-msse4.1', '-ffunction-sections', *inc, '-c', src, '-o', o], capture_output=True, text=True, **LOW)
            if r.returncode: raise SystemExit(u + r.stderr[-4000:])
        objs.append(o)
    r = subprocess.run([CC, *objs, '-o', exe, '-lsynchronization', '-lwinmm', '-Wl,/OPT:REF'], capture_output=True, text=True, **LOW)
    if r.returncode: raise SystemExit((r.stdout + r.stderr)[-4000:])
    return exe


def main():
    sched = open(TREE + '/tests/test_spurs_scheduler.c', 'rb').read().decode().replace('\r\n', '\n')
    kick = open(TREE + '/tests/test_spurs_coordinator_kick.c', 'rb').read().decode().replace('\r\n', '\n')
    old = '#include "../libs/spurs/cellSpurs.c"'
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for tree in (SRC,):
            new = '#include "%s"' % tree
            what = 'tree' if tree != SRC else 'changed'
            head = sched[:sched.index('int main(void)')]
            exes = [('scheduler', build(tmp, 'sched_' + what, sched.replace(old, new))), ('coordinator_kick', build(tmp, 'kick_' + what, kick.replace(old, new) + '\nunsigned long long ps3_ms_now(void) { return GetTickCount64(); }\n')),
                    ('count', build(tmp, 'count_' + what, head.replace(old, new) + COUNT))]
            for on in ((None,) if what == 'tree' else ('0', '1')):
                for n, exe in exes:
                    e = {k: v for k, v in os.environ.items() if not k.startswith(('SPU', 'PS3', 'DES_'))}
                    e['PS3_VERBOSE'] = '0'
                    if on: e['SPURS_WAKE_ONE'] = on
                    r = subprocess.run([exe], capture_output=True, text=True, env=e, timeout=60, **LOW)
                    print('---- %s, cellSpurs.c %s%s: %s' % (n, what, '' if on is None else ', SPURS_WAKE_ONE=' + on, 'ok' if not r.returncode else 'FAILED %d' % r.returncode))
                    print('\n'.join('  ' + l for l in r.stdout.splitlines() if not l.startswith('[')))
                    if r.returncode: bad = 1; print(r.stderr[-2000:])
    raise SystemExit(bad)


main()
