/* Process table, scheduler, fork, exit, wait. */
#include "proc.h"
#include "vfs.h"
#include "vm.h"

struct proc procs[NPROC];
struct proc *cur;

static struct proc *init_proc;
static struct proc *runq_head, *runq_tail;
static int next_pid = 1;
static u32 nprocs;

#define NBUCKET 32
static struct proc *sleepers[NBUCKET];

#define SLICE_MS 10
static u64 slice_ticks, slice_end;
static int need_resched;
static u64 run_since;           /* when cur got the CPU */

void user_return(void);         /* trap.S */

/* ---- scheduler ---- */

void make_runnable(struct proc *p)
{
    p->state = P_RUNNABLE;
    p->next = NULL;
    if (runq_tail) runq_tail->next = p;
    else runq_head = p;
    runq_tail = p;
}

/* Called from the timer interrupt. */
void sched_tick(void)
{
    if (!cur || cur->state != P_RUNNING) return;
    if (time_now() >= slice_end) {
        if (runq_head) need_resched = 1;
        slice_end = time_now() + slice_ticks;
    }
}

int sched_slice_end(u64 *when)
{
    *when = slice_end;
    return runq_head != NULL;
}

int sched_need_resched(void) { return need_resched; }

/* Pick the next process and switch to it. With nothing to run, idle right here
 * on the caller's stack: wfi wakes up for pending interrupts although they stay
 * disabled, and irq_poll then handles them.
 *
 * Interrupts are looked at on every call, not only when idle: processes that
 * hand the CPU to each other without ever leaving the kernel would otherwise
 * keep the clock, the keyboard and everybody who waits for them out for ever. */
void schedule(void)
{
    struct proc *prev = cur, *p;

    KASSERT(prev->state != P_RUNNING);
    prev->ticks += time_now() - run_since;      /* not the idling below */
    timer_program();
    irq_poll();
    while (!runq_head) {
        timer_program();
        cpu_wfi();
        irq_poll();
    }
    p = runq_head;
    runq_head = p->next;
    if (!runq_head) runq_tail = NULL;
    p->next = NULL;
    p->state = P_RUNNING;
    need_resched = 0;
    run_since = time_now();
    slice_end = time_now() + slice_ticks;
    if (p == prev) return;
    cur = p;
    vm_use(p->vm);
    context_switch(&prev->ksp, p->ksp);
    /* prev runs again: cur was set by whoever switched to it */
}

void yield(void)
{
    make_runnable(cur);
    schedule();
}

int breathe(void)
{
    timer_program();
    irq_poll();
    if (need_resched) yield();
    return sig_deliverable(cur) && !sig_stop_only() ? -N2D_EINTR : 0;
}

/* ---- sleeping ---- */

static u32 bucket(const void *chan) { return ((u32)chan >> 4) % NBUCKET; }

static void unsleep(struct proc *p, int reason)
{
    struct proc **pp = &sleepers[bucket(p->chan)];
    while (*pp != p) pp = &(*pp)->next;
    *pp = p->next;
    timer_stop(&p->timer);
    p->chan = NULL;
    p->wake_reason = reason;
    make_runnable(p);
}

static int do_sleep(const void *chan, int interruptible)
{
    u32 b = bucket(chan);

    if (interruptible && sig_deliverable(cur)) {
        timer_stop(&cur->timer);
        return sig_stop_only() ? 0 : -N2D_EINTR;
    }
    cur->chan = chan;
    cur->interruptible = interruptible;
    cur->state = P_SLEEPING;
    cur->next = sleepers[b];
    sleepers[b] = cur;
    schedule();
    /* Stopped and continued, perhaps both before we ran: go on. */
    if (cur->wake_reason == -N2D_EINTR && (sig_stop_only() || !sig_deliverable(cur))) return 0;
    return cur->wake_reason;
}

int sleep_on(const void *chan) { return do_sleep(chan, 1); }
void sleep_uninterruptible(const void *chan) { do_sleep(chan, 0); }

static void sleep_timeout(void *arg) { unsleep(arg, -N2D_ETIMEDOUT); }

int sleep_until(const void *chan, u64 deadline)
{
    cur->timer.fn = sleep_timeout;
    cur->timer.arg = cur;
    timer_start(&cur->timer, deadline);
    return do_sleep(chan, 1);
}

void wakeup(const void *chan)
{
    struct proc *p = sleepers[bucket(chan)], *next;
    for (; p; p = next) {
        next = p->next;
        if (p->chan == chan) unsleep(p, 0);
    }
}

/* Used by signal.c to interrupt a sleep. */
void sleep_interrupt(struct proc *p)
{
    if (p->state == P_SLEEPING && p->interruptible) unsleep(p, -N2D_EINTR);
}

/* ---- life cycle ---- */

struct proc *proc_find(int pid)
{
    u32 i;
    for (i = 0; i < NPROC; i++)
        if (procs[i].state != P_FREE && procs[i].pid == pid) return &procs[i];
    return NULL;
}

u32 proc_count(void) { return nprocs; }

static struct proc *proc_alloc(void)
{
    struct proc *p = NULL;
    u32 i, top;

    for (i = 0; i < NPROC; i++)
        if (procs[i].state == P_FREE) {
            p = &procs[i];
            break;
        }
    if (!p) return NULL;
    top = kstack_alloc(i + 1);
    if (!top) return NULL;
    memset(p, 0, sizeof *p);
    p->slot = i + 1;
    p->tf = (struct trapframe *)(top - TF_SIZE);
    /* First switch "returns" into user_return with sp at the trap frame. */
    p->ksp = (u32)p->tf - 64;
    *(u32 *)p->ksp = (u32)user_return;
    p->tf->status = SSTATUS_SPIE;
    do {
        p->pid = next_pid;
        next_pid = next_pid >= 30000 ? 2 : next_pid + 1;
        for (i = 0; i < NPROC; i++)
            if (procs[i].state != P_FREE && procs[i].pid == p->pid) break;
    } while (i < NPROC);
    nprocs++;
    return p;
}

static void proc_release(struct proc *p)
{
    kstack_free(p->slot);
    p->state = P_FREE;
    p->pid = 0;
    nprocs--;
}

/* First code of pid 1: runs as a normal process still in kernel mode. */
static void init_main(void)
{
    static const char *const argv[] = { "init", NULL };
    static const char *const envp[] = { "PATH=/bin", "HOME=/", NULL };
    int r = vfs_open_console(cur);
    if (r < 0) panic("cannot open the console: %d", r);
    r = kernel_exec("/bin/init", argv, envp);
    if (r < 0) panic("cannot run /bin/init: %d", r);
}

/* proc_alloc's first switch goes to user_return; init needs init_main first. */
void init_trampoline(void);     /* tramp.S */

void init_entry(void) { init_main(); }

void proc_start_init(void)
{
    static struct proc boot;
    struct proc *p = proc_alloc();

    KASSERT(p && p->pid == 1);
    slice_ticks = ms_to_ticks(SLICE_MS);
    str_copy(p->name, "init", sizeof p->name);
    p->vm = vm_create();
    p->cwd = vfs_root();
    KASSERT(p->vm && p->cwd);
    *(u32 *)p->ksp = (u32)init_trampoline;
    init_proc = p;
    make_runnable(p);
    boot.state = P_ZOMBIE;      /* never runs again */
    cur = &boot;
    schedule();
}

int proc_fork(void)
{
    struct proc *p = proc_alloc();
    u32 i;

    if (!p) return -N2D_EAGAIN;
    p->vm = vm_fork(cur->vm);
    if (!p->vm) {
        proc_release(p);
        return -N2D_ENOMEM;
    }
    *p->tf = *cur->tf;
    p->tf->x[R_A0] = 0;
    memcpy(p->sig, cur->sig, sizeof p->sig);
    p->sig_blocked = cur->sig_blocked;
    p->tty = cur->tty;
    p->parent = cur;
    p->cwd = inode_ref(cur->cwd);
    str_copy(p->name, cur->name, sizeof p->name);
    for (i = 0; i < NOFILE; i++) {
        p->fd[i] = cur->fd[i];
        if (p->fd[i].file) file_ref(p->fd[i].file);
    }
    make_runnable(p);
    return p->pid;
}

void proc_exit(int status)
{
    struct proc *p = cur;
    struct vm *vm = p->vm;
    u32 i;

    if (p == init_proc) {
        kprintf("init exited with status %d\n", status);
        vfs_sync();
        if (status == 0) machine_halt(0);
        machine_halt((status & 0x7f) ? 64u + ((u32)status & 0x7f) : (u32)status >> 8);
    }
    for (i = 0; i < NOFILE; i++) {
        if (p->fd[i].file) {
            struct file *f = p->fd[i].file;
            p->fd[i].file = NULL;
            file_close(f);
        }
    }
    inode_put(p->cwd);
    p->cwd = NULL;
    vm_use_kernel();
    p->vm = NULL;
    vm_destroy(vm);
    timer_stop(&p->timer);

    for (i = 0; i < NPROC; i++) {
        if (procs[i].state != P_FREE && procs[i].parent == p) {
            procs[i].parent = init_proc;
            if (procs[i].state == P_ZOMBIE) wakeup(init_proc);
        }
    }
    p->exit_status = status;
    p->state = P_ZOMBIE;
    sig_send(p->parent, N2D_SIGCHLD);
    wakeup(p->parent);
    schedule();
    panic("zombie scheduled");
}

/* pid > 0: that child; -1 or 0: any child. */
int proc_wait(int pid, u32 ustatus, u32 options)
{
    u32 i;
    int r;

    if (options & ~(u32)N2D_WNOHANG) return -N2D_EINVAL;
    for (;;) {
        int have = 0;
        for (i = 0; i < NPROC; i++) {
            struct proc *p = &procs[i];
            if (p->state == P_FREE || p->parent != cur) continue;
            if (pid < -1 || (pid > 0 && p->pid != pid)) continue;
            have = 1;
            if (p->state != P_ZOMBIE) continue;
            if (ustatus) {
                r = copy_to_user(ustatus, &p->exit_status, 4);
                if (r < 0) return r;
            }
            r = p->pid;
            proc_release(p);
            return r;
        }
        if (!have) return -N2D_ECHILD;
        if (options & N2D_WNOHANG) return 0;
        r = sleep_on(cur);
        if (r < 0) return r;
    }
}

/* What ps shows about the index-th process in the table. */
int sys_procinfo_k(u32 index, u32 ubuf)
{
    struct n2d_procinfo info;
    u32 i;

    for (i = 0; i < NPROC; i++) {
        struct proc *p = &procs[i];
        if (p->state == P_FREE || index--) continue;
        memset(&info, 0, sizeof info);
        info.pid = p->pid;
        info.ppid = p->parent ? p->parent->pid : 0;
        info.state = p->state == P_SLEEPING ? N2D_PS_SLEEPING : p->state == P_STOPPED ? N2D_PS_STOPPED
                     : p->state == P_ZOMBIE ? N2D_PS_ZOMBIE : N2D_PS_RUNNING;
        info.pages = p->vm ? vm_pages(p->vm) : 0;
        info.ticks = p->ticks + (p == cur ? time_now() - run_since : 0);
        str_copy(info.name, p->name, sizeof info.name);
        return copy_to_user(ubuf, &info, sizeof info);
    }
    return -N2D_ESRCH;
}
