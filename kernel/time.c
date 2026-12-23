/* Time keeping and one-shot timers on top of the time CSR and stimecmp.
 * The kernel is tickless: the comparator is armed for the earliest of the next
 * timer and the end of the running process's time slice. */
#include "kernel.h"
#include "proc.h"

static struct ktimer *timers;       /* sorted by deadline */
static u64 armed;

#define NEVER ((((u64)0xffffffffu) << 32) | 0xffffffffu)

void time_init(void)
{
    armed = NEVER;
    csr_set_stimecmp(NEVER);
}

void timer_stop(struct ktimer *t)
{
    struct ktimer **pp = &timers;
    if (!t->active) return;
    while (*pp != t) pp = &(*pp)->next;
    *pp = t->next;
    t->active = 0;
}

void timer_start(struct ktimer *t, u64 when)
{
    struct ktimer **pp = &timers;
    timer_stop(t);
    while (*pp && (*pp)->when <= when) pp = &(*pp)->next;
    t->when = when;
    t->next = *pp;
    t->active = 1;
    *pp = t;
}

void timer_run_expired(void)
{
    u64 now = time_now();
    while (timers && timers->when <= now) {
        struct ktimer *t = timers;
        timers = t->next;
        t->active = 0;
        t->fn(t->arg);
    }
}

void timer_program(void)
{
    u64 when = timers ? timers->when : NEVER;
    u64 slice;
    if (sched_slice_end(&slice) && slice < when) when = slice;
    if (when != armed) {
        armed = when;
        csr_set_stimecmp(when);
    }
}

u64 ms_to_ticks(u32 ms)
{
    u32 s = ms / 1000;
    return (u64)s * machine.hz + div64_32((u64)(ms - s * 1000) * machine.hz, 1000, NULL);
}

int timespec_to_ticks(const struct n2d_timespec *ts, u64 *ticks)
{
    u32 s;
    if (ts->tv_sec < 0 || ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000) return -N2D_EINVAL;
    s = ts->tv_sec > 0x7fffffff ? 0x7fffffffu : (u32)ts->tv_sec;
    /* round up so that a sleep never ends early */
    *ticks = (u64)s * machine.hz +
             div64_32((u64)(u32)ts->tv_nsec * machine.hz + 999999999u, 1000000000u, NULL);
    return 0;
}

void ticks_to_timespec(u64 ticks, struct n2d_timespec *ts)
{
    u32 rem;
    ts->tv_sec = (s64)div64_32(ticks, machine.hz, &rem);
    ts->tv_nsec = (int)div64_32((u64)rem * 1000000000u, machine.hz, NULL);
    ts->pad_ = 0;
}

s64 time_unix(void)
{
    return (s64)(machine.rtc_boot + div64_32(time_now(), machine.hz, NULL));
}
