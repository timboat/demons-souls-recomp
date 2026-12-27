/* Runtime functions the units under test call but whose own files the tests do not link. Weak, so a test that
 * does link the real one (spu_coherency.c) keeps it.
 *   ps3_prime_helper          runtime/syscalls/sys_ppu_thread.c: Android's core choice, nothing elsewhere (fix 470)
 *   spu_coh_notify_write_ppu  runtime/spu/spu_coherency.c; on Windows ppu_memory.h aliases it at link time */
#include <stdint.h>

void ps3_prime_helper(void);
void spu_coh_notify_write_ppu(uint32_t ea);
__attribute__((weak)) void ps3_prime_helper(void) {}
__attribute__((weak)) void spu_coh_notify_write_ppu(uint32_t ea) { (void)ea; }
