/* Signals. State is a pending and a blocked bit mask per process; delivery
 * happens on the way back to user mode. */
#include "proc.h"

void sleep_interrupt(struct proc *p);

#define UNBLOCKABLE (SIGBIT(N2D_SIGKILL) | SIGBIT(N2D_SIGSTOP))
#define STOPSIGS (SIGBIT(N2D_SIGSTOP) | SIGBIT(N2D_SIGTSTP))
#define DEFAULT_IGNORE (SIGBIT(N2D_SIGCHLD) | SIGBIT(N2D_SIGCONT) | SIGBIT(N2D_SIGWINCH))

/* What the handler finds on the user stack; restored by sigreturn. */
struct sigframe {
    u32 x[32];          /* x[0] = magic */
    u32 epc;
    u32 blocked;
    u32 pad[2];
};
#define SIGFRAME_MAGIC 0x4e324453u

static int ignored(struct proc *p, int sig)
{
    u32 h = (u32)p->sig[sig].handler;
    if (SIGBIT(sig) & UNBLOCKABLE) return 0;
    return h == N2D_SIG_IGN || (h == N2D_SIG_DFL && (SIGBIT(sig) & DEFAULT_IGNORE));
}

int sig_deliverable(struct proc *p)
{
    return (p->sig_pending & ~p->sig_blocked) != 0;
}

/* If all that waits for the current process is to be stopped, stop here, in the
 * middle of a blocking call, which goes on afterwards. Returns 1 if it did. */
int sig_stop_only(void)
{
    u32 ready = cur->sig_pending & ~cur->sig_blocked;
    if (ready == 0 || (ready & ~STOPSIGS)) return 0;
    if ((ready & SIGBIT(N2D_SIGTSTP)) && (u32)cur->sig[N2D_SIGTSTP].handler != N2D_SIG_DFL) return 0;
    cur->sig_pending &= ~ready;
    cur->state = P_STOPPED;
    schedule();
    return 1;
}

int sig_send(struct proc *p, int sig)
{
    if (!p || p->state == P_FREE || p->state == P_ZOMBIE) return 0;
    /* init only gets signals it asked for */
    if (p->pid == 1 && (u32)p->sig[sig].handler <= N2D_SIG_IGN) return 0;
    if (sig == N2D_SIGCONT || sig == N2D_SIGKILL) {
        p->sig_pending &= ~STOPSIGS;
        if (p->state == P_STOPPED) make_runnable(p);
    }
    if (SIGBIT(sig) & STOPSIGS) p->sig_pending &= ~SIGBIT(N2D_SIGCONT);
    if (ignored(p, sig)) return 0;
    p->sig_pending |= SIGBIT(sig);
    if (sig_deliverable(p)) sleep_interrupt(p);
    return 0;
}

int sig_kill(int pid, int sig)
{
    u32 i;
    int found = 0;

    if (sig < 0 || sig >= N2D_NSIG) return -N2D_EINVAL;
    if (pid > 0) {
        struct proc *p = proc_find(pid);
        if (!p) return -N2D_ESRCH;
        if (sig) sig_send(p, sig);
        return 0;
    }
    /* No process groups in v1: 0 and negative groups do not exist. */
    if (pid != -1) return pid == 0 ? -N2D_EINVAL : -N2D_ESRCH;
    for (i = 0; i < NPROC; i++) {
        struct proc *p = &procs[i];
        if (p->state == P_FREE || p->state == P_ZOMBIE || p->pid == 1 || p == cur) continue;
        found = 1;
        if (sig) sig_send(p, sig);
    }
    return found ? 0 : -N2D_ESRCH;
}

void sig_tty(struct tty *t, int sig)
{
    u32 i;
    for (i = 0; i < NPROC; i++)
        if (procs[i].state != P_FREE && procs[i].tty == t && procs[i].pid != 1) sig_send(&procs[i], sig);
}

/* A fault cannot be ignored or postponed: fall back to the default action. */
void sig_force(int sig)
{
    if (cur->sig_blocked & SIGBIT(sig) || (u32)cur->sig[sig].handler <= N2D_SIG_IGN) {
        cur->sig[sig].handler = (void (*)(int))N2D_SIG_DFL;
        cur->sig_blocked &= ~SIGBIT(sig);
    }
    cur->sig_pending |= SIGBIT(sig);
}

void sig_exec_reset(struct proc *p)
{
    int i;
    for (i = 1; i < N2D_NSIG; i++) {
        if ((u32)p->sig[i].handler != N2D_SIG_IGN) p->sig[i].handler = (void (*)(int))N2D_SIG_DFL;
        p->sig[i].mask = 0;
        p->sig[i].restorer = NULL;
    }
}

static int push_frame(struct trapframe *tf, int sig)
{
    struct n2d_sigaction *a = &cur->sig[sig];
    struct sigframe f;
    u32 sp = (tf->x[R_SP] - (u32)sizeof f) & ~15u;

    memcpy(f.x, tf->x, sizeof f.x);
    f.x[0] = SIGFRAME_MAGIC;
    f.epc = tf->epc;
    f.blocked = cur->sig_blocked;
    f.pad[0] = f.pad[1] = 0;
    if (copy_to_user(sp, &f, sizeof f) < 0) return -N2D_EFAULT;
    cur->sig_blocked |= (a->mask | SIGBIT(sig)) & ~UNBLOCKABLE;
    tf->x[R_SP] = sp;
    tf->x[R_RA] = (u32)a->restorer;
    tf->x[R_A0] = (u32)sig;
    tf->epc = (u32)a->handler & ~3u;
    return 0;
}

void sig_handle(struct trapframe *tf)
{
    u32 ready;

    while ((ready = cur->sig_pending & ~cur->sig_blocked) != 0) {
        int sig = 1;
        u32 h;
        if (ready & SIGBIT(N2D_SIGKILL)) sig = N2D_SIGKILL;
        else while (!(ready & SIGBIT(sig))) sig++;
        cur->sig_pending &= ~SIGBIT(sig);
        if (ignored(cur, sig)) continue;
        h = (u32)cur->sig[sig].handler;
        if ((SIGBIT(sig) & UNBLOCKABLE) || h == N2D_SIG_DFL) {
            if (SIGBIT(sig) & STOPSIGS) {
                cur->state = P_STOPPED;
                schedule();
                continue;
            }
            proc_exit(sig);
        }
        if (push_frame(tf, sig) < 0) {
            kprintf("pid %d (%s): no stack for signal %d\n", cur->pid, cur->name, sig);
            proc_exit(N2D_SIGSEGV);
        }
        /* Go on: a signal the handler does not block is delivered on top, never
         * left pending while user code runs. */
    }
}

int sys_sigaction_k(u32 sig, u32 act, u32 old)
{
    struct n2d_sigaction a;

    if (sig < 1 || sig >= N2D_NSIG) return -N2D_EINVAL;
    if (act) {
        if (copy_from_user(&a, act, sizeof a) < 0) return -N2D_EFAULT;
        if ((SIGBIT(sig) & UNBLOCKABLE) || a.flags != 0) return -N2D_EINVAL;
    }
    if (old && copy_to_user(old, &cur->sig[sig], sizeof a) < 0) return -N2D_EFAULT;
    if (act) {
        cur->sig[sig] = a;
        if (ignored(cur, (int)sig)) cur->sig_pending &= ~SIGBIT(sig);
    }
    return 0;
}

int sys_sigprocmask_k(u32 how, u32 set, u32 old)
{
    u32 s = 0, prev = cur->sig_blocked;

    if (set && copy_from_user(&s, set, 4) < 0) return -N2D_EFAULT;
    if (set && how > N2D_SIG_SETMASK) return -N2D_EINVAL;
    if (old && copy_to_user(old, &prev, 4) < 0) return -N2D_EFAULT;
    if (set) {
        if (how == N2D_SIG_BLOCK) cur->sig_blocked |= s;
        else if (how == N2D_SIG_UNBLOCK) cur->sig_blocked &= ~s;
        else cur->sig_blocked = s;
        cur->sig_blocked &= ~UNBLOCKABLE;
    }
    return 0;
}

/* The restorer stub executes ecall with sp still at the frame. */
int sys_sigreturn_k(struct trapframe *tf)
{
    struct sigframe f;
    u32 i;

    if (copy_from_user(&f, tf->x[R_SP], sizeof f) < 0 || f.x[0] != SIGFRAME_MAGIC) {
        sig_force(N2D_SIGSEGV);
        return -N2D_EFAULT;
    }
    for (i = 1; i < 32; i++) tf->x[i] = f.x[i];
    tf->epc = f.epc & ~3u;
    cur->sig_blocked = f.blocked & ~UNBLOCKABLE;
    cur->in_sigreturn = 1;
    return 0;
}
