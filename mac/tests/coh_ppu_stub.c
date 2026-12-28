/* spu_coh_notify_write_ppu is an MSVC linker alias (ppu_memory.h); clang needs a real one to link the test. */
#include <stdint.h>
void spu_coh_notify_write(uint32_t addr);
void spu_coh_notify_write_ppu(uint32_t addr);
void spu_coh_notify_write_ppu(uint32_t addr) { spu_coh_notify_write(addr); }
