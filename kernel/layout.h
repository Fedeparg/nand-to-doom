/* Address-space layout (documented in kernel/docs/MEMORY.md) and trap-frame
 * offsets. Usable from .S files. */
#ifndef K_LAYOUT_H
#define K_LAYOUT_H

#include <n2d/defs.h>

/* User half */
#define USER_BASE 0x00001000
#define USER_TOP 0x80000000          /* exclusive; everything above is kernel */
#define USER_STACK_TOP N2D_USER_STACK_TOP
#define USER_STACK_MAX 0x00800000    /* the stack grows on demand up to 8 MiB */
#define USER_MMAP_TOP (N2D_USER_STACK_TOP - 0x00810000)

/* Kernel half: RAM is identity mapped, devices are not. */
#define KDEV_OFFSET 0xC0000000       /* VA = PA + KDEV_OFFSET for PA < 0x20000000 */
#define KFB_BASE 0xE0000000          /* framebuffer pixels */
#define KSTACK_BASE 0xF0000000       /* kernel stacks: one 4 MiB region */
#define KSTACK_SLOT 0x8000           /* 16 KiB guard below 16 KiB stack */
#define KSTACK_SIZE 0x4000
#define KSTACK_BIT 14                /* set in every valid stack address */
#define NPROC 127                    /* + slot 0 for the boot context = 128 slots */

/* struct trapframe: x0..x31, epc, status, cause, tval */
#define TF_EPC 128
#define TF_STATUS 132
#define TF_CAUSE 136
#define TF_TVAL 140
#define TF_SIZE 144

/* sstatus */
#define SSTATUS_SIE 0x00000002
#define SSTATUS_SPIE 0x00000020
#define SSTATUS_SPP 0x00000100
#define SSTATUS_SUM 0x00040000

/* sie / sip */
#define SIP_STIP 0x00000020
#define SIP_SEIP 0x00000200

/* CSR numbers an assembler may not know by name */
#define CSR_STIMECMP 0x14D
#define CSR_STIMECMPH 0x15D
#define CSR_MENVCFGH 0x31A

/* Kernel failure codes given to the test finisher */
#define HALT_PANIC 101
#define HALT_MTRAP 102
#define HALT_KSTACK 103

#endif
