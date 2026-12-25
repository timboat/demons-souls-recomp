/* A small stand-in for the lifter's ppu_recomp.h, for test_lock_native.cpp on a machine without a build folder: only what
 * project/ds_lock_native.cpp uses. */
#pragma once
#include <stdint.h>
#include <string.h>
#if defined(_MSC_VER)
#define PPU_THREAD_LOCAL __declspec(thread)
#else
#define PPU_THREAD_LOCAL __thread
#endif
struct ppu_context { uint64_t gpr[32]; double fpr[32]; uint64_t vr[32][2], lr, ctr, thread_id; uint32_t cr, xer; };
extern "C" {
extern uint8_t* vm_base;
uint8_t vm_read8(uint64_t a);
uint16_t vm_read16(uint64_t a);
uint32_t vm_read32(uint64_t a);
uint64_t vm_read64(uint64_t a);
void vm_write8(uint64_t a, uint8_t v);
void vm_write16(uint64_t a, uint16_t v);
void vm_write32(uint64_t a, uint32_t v);
void vm_write64(uint64_t a, uint64_t v);
}
