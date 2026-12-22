/* fx_spu_check.c's link needs these because other blocks of the image use them; the two functions under test never do:
 * calling one ends the test. A file of its own, without the headers that give their real types. */
#include <stdio.h>
#include <stdlib.h>
#define NEVER(name) void name(void) { fprintf(stderr, "fx_spu_check: %s was called\n", #name); exit(3); }
NEVER(spu_getllar_poll_wait) NEVER(spu_halt) NEVER(spu_rchcnt) NEVER(spu_rdch) NEVER(spu_rdch_lr_wait)
NEVER(spu_register_function) NEVER(spu_stop) NEVER(spu_wrch) NEVER(spu_wrch_mfc_dma) NEVER(spu_wrch_mfc_getllar)
NEVER(spu_wrch_mfc_putllc) NEVER(spu_wrch_mfc_tagupd) NEVER(spu_wrch_light) NEVER(spu_rdch_dispq_wait) NEVER(ps3_hot_thread)
unsigned long long g_spu_mfc_cache_gen, g_spu_stack_reset_count; int g_spu_wrch_diag, g_yz_lockstep_on;
