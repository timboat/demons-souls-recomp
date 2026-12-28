/* "Close the game" on Windows (ps3_host_quit, cellSysutil.c; NOTES 497): with an exit handler that never returns the process
 * still ends, with 0, and not before a save is written. By hand, in deps/ps3recomp:
 *   clang -std=gnu17 -I include -I . -D_CRT_SECURE_NO_WARNINGS ../../mac/tests/test_host_quit_win.c -o t.exe && t.exe */
#include "libs/system/cellSysutil.c"
#include <windows.h>
uint8_t* vm_base; uint32_t ppu_vm_size;
void np_psnr_pump(void) {}
void cellMsgDialog_tick(void) {}
void ps3_np_eula_tick(void) {}
void vm_write8(uint64_t a, uint8_t v) { (void)a; (void)v; }
void vm_write32(uint64_t a, uint32_t v) { (void)a; (void)v; }
const char* cellGame_get_title_id(void) { return ""; }
static ULONGLONG t0;
int ps3_savedata_busy(void) { return GetTickCount64() - t0 < 4000; }      /* longer than the guard waits */
static void at_end(void)
{
    const ULONGLONG t = GetTickCount64() - t0;
    if (t < 4000) TerminateProcess(GetCurrentProcess(), 1);
    printf("exit handler after %llu ms: it hangs now\n", t);
    fflush(stdout);
    Sleep(INFINITE);
}
int main(void)
{
    _putenv("PS3_QUIT_GRACE_MS=100");
    atexit(at_end);
    t0 = GetTickCount64();
    ps3_host_quit("test");
    Sleep(15000);
    TerminateProcess(GetCurrentProcess(), 9);      /* nothing ended it */
    return 9;
}
