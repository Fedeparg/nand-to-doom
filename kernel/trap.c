/* Trap handling in C, and the panic path. */
#include "proc.h"
#include "vm.h"

void trap_entry(void);
void uaccess_begin(void);
void uaccess_end(void);
void uaccess_fault(void);

#define CAUSE_IRQ 0x80000000u
enum {
    C_IADDR = 0, C_IACCESS, C_ILLEGAL, C_BREAK, C_LADDR, C_LACCESS, C_SADDR, C_SACCESS,
    C_ECALL_U, C_IPAGE = 12, C_LPAGE = 13, C_SPAGE = 15
};

static int panicking;

void trap_init(void) { csr_set_stvec((u32)trap_entry); }

void dump_trapframe(const struct trapframe *tf)
{
    static const char *const names[32] = {
        "--", "ra", "sp", "gp", "tp", "t0", "t1", "t2", "s0", "s1", "a0", "a1", "a2", "a3", "a4", "a5",
        "a6", "a7", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "10", "11", "t3", "t4", "t5", "t6"
    };
    int i;
    kprintf("cause %x epc %08x tval %08x status %08x\n", tf->cause, tf->epc, tf->tval, tf->status);
    for (i = 1; i < 32; i++) kprintf("%s %08x%c", names[i], tf->x[i], i % 6 == 0 || i == 31 ? '\n' : ' ');
}

static void die(u32 code)
{
    if (cur && cur->pid) kprintf("current: pid %d (%s)\n", cur->pid, cur->name);
    kprintf("halting.\n");
    machine_halt(code);
}

/* regs: the caller's registers as panic() found them; epc = its return address. */
void vpanic(const char *fmt, const u32 *args, struct trapframe *regs)
{
    static char buf[256];
    if (panicking++) machine_halt(HALT_PANIC);
    fmt_format(buf, sizeof buf, fmt, args);
    kprintf("\nkernel panic: %s\n", buf);
    regs->cause = regs->tval = regs->status = 0;
    dump_trapframe(regs);
    die(HALT_PANIC);
}

void early_panic(u32 cause, u32 epc, u32 tval)
{
    panic("early trap: cause %x epc %x tval %x", cause, epc, tval);
}

void kstack_overflow(u32 cause, u32 epc, u32 tval, u32 sp)
{
    kprintf("\nkernel panic: kernel stack overflow: cause %x epc %x tval %x sp %x\n", cause, epc, tval, sp);
    die(HALT_KSTACK);
}

/* Synchronous exception in kernel mode. */
void kernel_trap(struct trapframe *tf)
{
    u32 c = tf->cause;

    if (tf->epc >= (u32)uaccess_begin && tf->epc < (u32)uaccess_end && c <= C_SPAGE) {
        if ((c == C_LPAGE || c == C_SPAGE) && tf->tval < USER_TOP && cur && cur->vm &&
            vm_fault(cur->vm, tf->tval, c == C_SPAGE ? N2D_PROT_WRITE : N2D_PROT_READ) == 0)
            return;                         /* retry */
        tf->epc = (u32)uaccess_fault;
        return;
    }
    if (panicking++) machine_halt(HALT_PANIC);
    kprintf("\nkernel panic: exception in kernel mode\n");
    dump_trapframe(tf);
    die(HALT_PANIC);
}

static void user_fault(struct trapframe *tf, int sig)
{
    /* Report only faults that will kill. */
    if ((u32)cur->sig[sig].handler <= N2D_SIG_IGN || (cur->sig_blocked & SIGBIT(sig)))
        kprintf("pid %d (%s): killed by signal %d: cause %u epc %08x addr %08x\n",
                cur->pid, cur->name, sig, tf->cause, tf->epc, tf->tval);
    sig_force(sig);
}

void user_trap(struct trapframe *tf)
{
    u32 c = tf->cause;
    int r;

    if (c & CAUSE_IRQ) {
        irq_poll();
    } else {
        switch (c) {
        case C_ECALL_U:
            tf->epc += 4;
            syscall_dispatch(tf);
            break;
        case C_IPAGE:
        case C_LPAGE:
        case C_SPAGE:
            r = -N2D_EFAULT;
            if (tf->tval < USER_TOP)
                r = vm_fault(cur->vm, tf->tval,
                             c == C_IPAGE ? N2D_PROT_EXEC : c == C_SPAGE ? N2D_PROT_WRITE : N2D_PROT_READ);
            if (r == -N2D_ENOMEM) {
                kprintf("pid %d (%s): out of memory\n", cur->pid, cur->name);
                sig_send(cur, N2D_SIGKILL);
                if (cur->pid == 1) panic("init is out of memory");
            } else if (r < 0) {
                user_fault(tf, N2D_SIGSEGV);
            }
            break;
        case C_ILLEGAL: user_fault(tf, N2D_SIGILL); break;
        case C_BREAK: user_fault(tf, N2D_SIGTRAP); break;
        case C_IADDR:
        case C_LADDR:
        case C_SADDR:
        case C_IACCESS:
        case C_LACCESS:
        case C_SACCESS: user_fault(tf, N2D_SIGBUS); break;
        default:
            dump_trapframe(tf);
            panic("unexpected trap from user mode");
        }
    }
    if (sched_need_resched()) yield();
    sig_handle(tf);
    timer_program();
    tf->status = SSTATUS_SPIE;      /* user mode, interrupts on after sret */
}
