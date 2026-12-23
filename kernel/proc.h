/* Processes, scheduling, signals. */
#ifndef K_PROC_H
#define K_PROC_H

#include "kernel.h"

struct vm;
struct file;
struct inode;
struct tty;

struct trapframe {
    u32 x[32];          /* x[2] = user sp, x[10] = a0, x[17] = a7 */
    u32 epc, status, cause, tval;
};

enum { R_RA = 1, R_SP = 2, R_A0 = 10, R_A1 = 11, R_A2 = 12, R_A7 = 17 };

enum proc_state { P_FREE, P_RUNNABLE, P_RUNNING, P_SLEEPING, P_STOPPED, P_ZOMBIE };

#define NOFILE 128
#define FD_CLOEXEC_FLAG 1

struct fdent {
    struct file *file;
    u32 flags;
};

struct proc {
    int pid;
    enum proc_state state;
    struct proc *parent;
    struct proc *next;          /* run queue or sleep bucket */
    u32 slot;                   /* kernel stack slot */
    u32 ksp;                    /* saved kernel stack pointer */
    struct trapframe *tf;
    struct vm *vm;
    char name[16];
    u64 ticks;                  /* CPU time used */

    const void *chan;           /* what it sleeps on */
    int interruptible;
    int wake_reason;            /* 0, -EINTR, -ETIMEDOUT */
    struct ktimer timer;

    u32 sig_pending, sig_blocked;
    struct n2d_sigaction sig[N2D_NSIG];
    int in_sigreturn;           /* do not overwrite a0 */

    int exit_status;            /* wait4 encoding */
    struct tty *tty;            /* controlling terminal: receives its ^C; may be NULL */
    struct inode *cwd;
    struct fdent fd[NOFILE];
};

extern struct proc *cur;        /* running process; NULL only during boot */
extern struct proc procs[NPROC];

/* proc.c */
void proc_start_init(void);     /* creates pid 1 and enters the scheduler; no return */
int proc_fork(void);
void proc_exit(int status) /* status in wait4 encoding; no return */;
int proc_wait(int pid, u32 ustatus, u32 options);
struct proc *proc_find(int pid);
u32 proc_count(void);
int sys_procinfo_k(u32 index, u32 ubuf);

/* sched part of proc.c */
void schedule(void);            /* give up the CPU; the caller has set cur->state */
void yield(void);
int breathe(void);                      /* for long loops that hold nothing: interrupts, other processes; -EINTR to stop */
void sched_tick(void);
int sched_slice_end(u64 *when); /* is a slice limit in force, and when */
int sched_need_resched(void);
void make_runnable(struct proc *p);
/* Sleep until wakeup(chan). Returns 0 or -EINTR. The kernel is not preemptible,
 * so testing the condition before sleeping needs no lock. Always re-test after. */
int sleep_on(const void *chan);
/* Same with an absolute deadline in ticks: also -ETIMEDOUT. */
int sleep_until(const void *chan, u64 deadline);
void sleep_uninterruptible(const void *chan);
void wakeup(const void *chan);

/* signal.c */
#define SIGBIT(s) (1u << ((s) - 1))
int sig_send(struct proc *p, int sig);
int sig_kill(int pid, int sig);         /* kill(2) semantics */
int sig_deliverable(struct proc *p);    /* anything that must be acted on now */
int sig_stop_only(void);                 /* stops the current process if that is all there is */
void sig_handle(struct trapframe *tf);  /* on the way back to user mode */
void sig_exec_reset(struct proc *p);
void sig_force(int sig);                /* synchronous fault in cur */
void sig_tty(struct tty *t, int sig);   /* to every process whose terminal it is */
int sys_sigaction_k(u32 sig, u32 act, u32 old);
int sys_sigprocmask_k(u32 how, u32 set, u32 old);
int sys_sigreturn_k(struct trapframe *tf);

/* exec.c */
int do_execve(const char *path, u32 uargv, u32 uenvp);
int kernel_exec(const char *path, const char *const *argv, const char *const *envp);

/* syscall.c */
void syscall_dispatch(struct trapframe *tf);

/* trap.c */
void trap_init(void);
void dump_trapframe(const struct trapframe *tf);

#endif
