/* C-callable access to supervisor CSRs and fences. */
#include "layout.h"
    .section .text

    .globl csr_sip
csr_sip:
    csrr a0, sip
    ret

    .globl csr_set_sie
csr_set_sie:
    csrw sie, a0
    ret

    .globl csr_set_stvec
csr_set_stvec:
    csrw stvec, a0
    ret

    .globl csr_set_satp             /* also flushes the TLB */
csr_set_satp:
    csrw satp, a0
    sfence.vma
    ret

    .globl tlb_flush_page
tlb_flush_page:
    sfence.vma a0
    ret

    .globl tlb_flush_all
tlb_flush_all:
    sfence.vma
    ret

    .globl icache_flush
icache_flush:
    fence.i
    ret

    .globl cpu_wfi
cpu_wfi:
    wfi
    ret

    .globl time_now                 /* u64 time_now(void) */
time_now:
1:  rdtimeh a1
    rdtime a0
    rdtimeh a2
    bne a1, a2, 1b
    ret

    .globl csr_set_stimecmp         /* (u64 when), no spurious match on the way */
csr_set_stimecmp:
    li a2, -1
    csrw CSR_STIMECMP, a2
    csrw CSR_STIMECMPH, a1
    csrw CSR_STIMECMP, a0
    ret
