/* The lwmutex calls and the reservation list by themselves (test_lwmutex_resv.py cuts them out of the runtime). */
#include <windows.h>
#include <intrin.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <thread>
#include <vector>
struct ppu_context { uint64_t gpr[32]; uint64_t thread_id; uint64_t reserve_addr; };
static uint8_t g_mem[0x20000];
static uint32_t vm_read32(uint32_t a) { return _byteswap_ulong(*(uint32_t*)(g_mem + a)); }
static void vm_write32(uint32_t a, uint32_t v) { *(uint32_t*)(g_mem + a) = _byteswap_ulong(v); }
#include "lwmutex.inc"
#include "resv.inc"
volatile long long g_gcm_ref_pub_count;
extern "C" unsigned long long ppu_thread_cpu_us(unsigned) { return 0; }
extern "C" unsigned ppu_thread_prof_pc(unsigned) { return 0; }
extern "C" void ppu_thread_note_block(uint64_t) {}

static int g_bad;
#define CHECK(c) do { if (!(c)) { g_bad++; printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)
static uint32_t call(void (*fn)(ppu_context*), uint64_t tid, uint32_t lwm, uint64_t r4 = 0)
{ ppu_context c = {}; c.thread_id = tid; c.gpr[3] = lwm; c.gpr[4] = r4; fn(&c); if (c.gpr[3]) CHECK(c.gpr[3] >> 32 == 0xFFFFFFFFu); return (uint32_t)c.gpr[3]; }

static void lwmutex()
{
    const uint32_t A = 0x1000, B = 0x1100;
    call(sys_lwmutex_create, 1, A);
    CHECK(call(sys_lwmutex_trylock, 1, A) == 0);                       /* free */
    CHECK(vm_read32(A) == 1 && vm_read32(A + 12) == 1);
    CHECK(call(sys_lwmutex_trylock, 2, A) == 0x8001000Au);             /* another thread's: EBUSY, and nothing changed */
    CHECK(vm_read32(A) == 1 && vm_read32(A + 12) == 1);
    CHECK(call(sys_lwmutex_lock, 2, A, 2000) == 0x8001000Bu);          /* a lock whose time runs out: ETIMEDOUT as before */
    CHECK(call(sys_lwmutex_trylock, 1, A) == 0 && vm_read32(A + 12) == 2);   /* the holder's own again: one more */
    call(sys_lwmutex_unlock, 1, A);
    CHECK(call(sys_lwmutex_trylock, 2, A) == 0x8001000Au);             /* still held once */
    call(sys_lwmutex_unlock, 1, A);
    CHECK(call(sys_lwmutex_trylock, 2, A) == 0 && vm_read32(A) == 2);  /* free now */
    call(sys_lwmutex_unlock, 2, A);
    CHECK(call(sys_lwmutex_trylock, 1, B) == 0);                       /* never created (zeros): a free lock, as for sys_lwmutex_lock */
    CHECK(call(sys_lwmutex_trylock, 2, B) == 0x8001000Au);
    CHECK(call(sys_lwmutex_trylock, 1, 0) == 0);                       /* address 0: goes on without a lock, as before */
    /* two threads that count under a try-lock */
    call(sys_lwmutex_create, 1, A);
    int n = 0; std::atomic<int> busy{0};
    auto work = [&](int tid) { for (int i = 0; i < 100000; i++) { for (;;) { const uint32_t r = call(sys_lwmutex_trylock, tid, A); if (!r) break; CHECK(r == 0x8001000Au); busy++; YieldProcessor(); }
                                                                 n++; call(sys_lwmutex_unlock, tid, A); } };
    std::thread a(work, 1), b(work, 2); a.join(); b.join();
    printf("try-lock: 2 x 100000 rounds, counted %d, busy %d times\n", n, busy.load());
    CHECK(n == 200000);
}

static void resv(bool full)
{
    static ppu_context c[200];
    for (auto& x : c) x.reserve_addr = PPU_RESV_INVALID;
    /* 65 contexts (main and the 64 thread slots), each started 40 times, from 8 threads at once */
    std::vector<std::thread> t;
    for (int k = 0; k < 8; k++) t.emplace_back([k] { for (int r = 0; r < 5; r++) for (int i = 0; i < 65; i++) ppu_resv_register(&c[(i * 7 + k * 11) % 65]); });
    for (auto& x : t) x.join();
    printf("reservations: %d starts, %ld contexts in the list\n", 8 * 5 * 65, resv_ctx_count());
    CHECK(resv_ctx_count() == 65);
    for (int i = 0; i < 65; i++) { int n = 0; for (long j = 0; j < resv_ctx_count(); j++) n += g_resv_ctxs[j] == &c[i]; CHECK(n == 1); }
    for (int i = 0; i < 65; i++) c[i].reserve_addr = 0x5000;
    c[3].reserve_addr = 0x5004;
    ppu_resv_break_store(0x5000);
    for (int i = 0; i < 65; i++) CHECK(c[i].reserve_addr == (i == 3 ? 0x5004 : PPU_RESV_INVALID));
    for (int i = 65; i < PPU_RESV_MAX; i++) ppu_resv_register(&c[i]);
    CHECK(resv_ctx_count() == PPU_RESV_MAX);
    ppu_resv_register(&c[0]);                                          /* a full list still knows its own */
    CHECK(resv_ctx_count() == PPU_RESV_MAX);
    if (full) { ppu_resv_register(&c[PPU_RESV_MAX]); puts("went on"); }
}

int main(int argc, char** argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    const bool full = argc > 1 && !strcmp(argv[1], "full");
    if (!full) lwmutex();
    resv(full);
    printf("%s\n", g_bad ? "FAIL" : "PASS");
    return g_bad != 0;
}
