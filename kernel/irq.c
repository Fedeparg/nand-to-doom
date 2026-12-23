/* Interrupts: the PLIC (S-mode context) and the timer. Handlers run with
 * interrupts disabled: from user_trap, and where the kernel gives the processor
 * away or pauses (schedule, breathe). */
#include "kernel.h"
#include "proc.h"

#define NIRQ 32
#define PLIC_SENABLE (N2D_PLIC_BASE + 0x2080)
#define PLIC_STHRESHOLD (N2D_PLIC_BASE + 0x201000)
#define PLIC_SCLAIM (N2D_PLIC_BASE + 0x201004)

static void (*handlers[NIRQ])(void);

void irq_init(void)
{
    mmio_w32(dev_va(PLIC_SENABLE), 0);
    mmio_w32(dev_va(PLIC_STHRESHOLD), 0);
    csr_set_sie(SIP_STIP | SIP_SEIP);
}

void irq_register(u32 irq, void (*fn)(void))
{
    KASSERT(irq > 0 && irq < NIRQ);
    handlers[irq] = fn;
    mmio_w32(dev_va(N2D_PLIC_BASE + 4 * irq), 1);
    mmio_w32(dev_va(PLIC_SENABLE), mmio_r32(dev_va(PLIC_SENABLE)) | (1u << irq));
}

void irq_poll(void)
{
    u32 pending = csr_sip();

    if (pending & SIP_SEIP) {
        for (;;) {
            u32 irq = mmio_r32(dev_va(PLIC_SCLAIM));
            if (irq == 0) break;
            if (irq < NIRQ && handlers[irq]) handlers[irq]();
            mmio_w32(dev_va(PLIC_SCLAIM), irq);
        }
    }
    if (pending & SIP_STIP) {
        timer_run_expired();
        sched_tick();
        timer_program();
    }
}
