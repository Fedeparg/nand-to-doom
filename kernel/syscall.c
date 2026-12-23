/* System call dispatch, and the calls that belong to no other file. */
#include "proc.h"
#include "net_if.h"
#include "vfs.h"
#include "vm.h"

int random_to_user(u32 ubuf, u32 n);

static int sys_clock_gettime(u32 clock, u32 uts)
{
    struct n2d_timespec ts;
    if (clock != N2D_CLOCK_REALTIME && clock != N2D_CLOCK_MONOTONIC) return -N2D_EINVAL;
    ticks_to_timespec(time_now(), &ts);
    if (clock == N2D_CLOCK_REALTIME) ts.tv_sec += (s64)machine.rtc_boot;
    return copy_to_user(uts, &ts, sizeof ts);
}

static int sys_nanosleep(u32 ureq, u32 urem)
{
    struct n2d_timespec ts;
    static int never;
    u64 ticks, end, now;
    int r;

    if (copy_from_user(&ts, ureq, sizeof ts) < 0) return -N2D_EFAULT;
    r = timespec_to_ticks(&ts, &ticks);
    if (r < 0) return r;
    if (ticks == 0) {
        yield();
        return 0;
    }
    end = time_now() + ticks;
    do r = sleep_until(&never, end); while (r == 0);        /* 0: only stopped for a while */
    if (r == -N2D_ETIMEDOUT) return 0;
    if (r == -N2D_EINTR && urem) {
        now = time_now();
        ticks_to_timespec(now < end ? end - now : 0, &ts);
        if (copy_to_user(urem, &ts, sizeof ts) < 0) return -N2D_EFAULT;
    }
    return r;
}

static int sys_uname(u32 ubuf)
{
    struct n2d_utsname u;
    memset(&u, 0, sizeof u);
    str_copy(u.sysname, "N2D", sizeof u.sysname);
    str_copy(u.nodename, "n2d", sizeof u.nodename);
    str_copy(u.release, "1.0", sizeof u.release);
    str_copy(u.version, "1", sizeof u.version);
    str_copy(u.machine, "rv32ima", sizeof u.machine);
    return copy_to_user(ubuf, &u, sizeof u);
}

static int sys_mmap(u32 addr, u32 len, u32 prot, u32 flags, u32 fd, u32 off)
{
    u32 type = flags & (N2D_MAP_SHARED | N2D_MAP_PRIVATE), aflags = 0, phys = 0;
    const u32 *pages = NULL;
    struct file *f = NULL;
    int r;

    if (len == 0 || len > USER_TOP || (off & PAGE_MASK) || (type != N2D_MAP_SHARED && type != N2D_MAP_PRIVATE) ||
        (prot & ~7u) || (flags & ~(u32)(N2D_MAP_SHARED | N2D_MAP_PRIVATE | N2D_MAP_FIXED | N2D_MAP_ANONYMOUS)))
        return -N2D_EINVAL;
    len = PG_UP(len);
    /* the hardware cannot express write-only or execute-only here */
    if (prot & (N2D_PROT_WRITE | N2D_PROT_EXEC)) prot |= N2D_PROT_READ;

    if (!(flags & N2D_MAP_ANONYMOUS)) {
        f = fd_get(fd);
        if (!f) return -N2D_EBADF;
        if ((f->flags & N2D_O_ACCMODE) == N2D_O_WRONLY) return -N2D_EACCES;
        if (type == N2D_MAP_SHARED) {
            if (!f->ops->mmap && !f->ops->pages) return -N2D_ENODEV;
            if ((prot & N2D_PROT_WRITE) && (f->flags & N2D_O_ACCMODE) == N2D_O_RDONLY) return -N2D_EACCES;
            if (f->ops->pages) r = f->ops->pages(f, off >> PAGE_SHIFT, len >> PAGE_SHIFT, &pages);
            else r = f->ops->mmap(f, off, len, &phys);
            if (r < 0) return r;
            aflags = AREA_SHARED | AREA_DEVICE;
        } else if (!f->inode || (f->inode->mode & N2D_S_IFMT) != N2D_S_IFREG) {
            return -N2D_ENODEV;
        }
    } else if (type == N2D_MAP_SHARED) {
        aflags = AREA_SHARED;
    }

    if (flags & N2D_MAP_FIXED) {
        if ((addr & PAGE_MASK) || addr < USER_BASE || addr >= USER_MMAP_TOP || len > USER_MMAP_TOP - addr)
            return -N2D_EINVAL;
        r = vm_unmap(cur->vm, addr, len);
        if (r < 0) return r;
    } else {
        addr = vm_find_gap(cur->vm, len);
        if (!addr) return -N2D_ENOMEM;
    }
    if (pages) r = vm_map_pages(cur->vm, addr, pages, len >> PAGE_SHIFT, prot);
    else r = vm_map(cur->vm, addr, len, prot, aflags, phys);
    if (r < 0) return r;
    if (f && type == N2D_MAP_PRIVATE) {
        /* Private file mappings are read in full here; the rest of the last page is zero. */
        void *page = page_alloc(0);
        u32 done = 0;
        r = page ? 0 : -N2D_ENOMEM;
        while (r >= 0 && done < len && prot) {
            r = vfs_read(f->inode, off + done, page, PAGE_SIZE);
            if (r <= 0) break;
            r = vm_poke(cur->vm, addr + done, page, (u32)r);
            done += PAGE_SIZE;
        }
        if (page) page_free(page);
        if (r < 0) {
            vm_unmap(cur->vm, addr, len);
            return r;
        }
        icache_flush();
    }
    return (int)addr;
}

static int sys_munmap(u32 addr, u32 len)
{
    if ((addr & PAGE_MASK) || len == 0 || !user_range_ok(addr, len)) return -N2D_EINVAL;
    return vm_unmap(cur->vm, addr, PG_UP(len));
}

static int sys_execve(u32 upath, u32 uargv, u32 uenvp)
{
    char *path = kmalloc(PATH_MAX_);
    int r;
    if (!path) return -N2D_ENOMEM;
    r = copy_str_from_user(path, upath, PATH_MAX_);
    if (r >= 0) r = *path ? do_execve(path, uargv, uenvp) : -N2D_ENOENT;
    kfree(path);
    return r;
}

static int sys_reboot(u32 how)
{
    if (how > 1) return -N2D_EINVAL;
    vfs_sync();
    if (how == 1) machine_reset();
    machine_halt(0);
    return 0;
}

void syscall_dispatch(struct trapframe *tf)
{
    u32 a = tf->x[10], b = tf->x[11], c = tf->x[12], d = tf->x[13], e = tf->x[14], f = tf->x[15];
    int r;

    switch (tf->x[R_A7]) {
    case SYS_getcwd: r = sys_getcwd_k(a, b); break;
    case SYS_dup: r = sys_dup_k(a); break;
    case SYS_dup3: r = sys_dup3_k(a, b, c); break;
    case SYS_fcntl: r = sys_fcntl_k(a, b, c); break;
    case SYS_ioctl: r = sys_ioctl_k(a, b, c); break;
    case SYS_mkdirat: r = sys_mkdirat_k((int)a, b, c); break;
    case SYS_unlinkat: r = sys_unlinkat_k((int)a, b, c); break;
    case SYS_renameat: r = sys_renameat_k((int)a, b, (int)c, d); break;
    case SYS_ftruncate: r = sys_ftruncate_k(a, (int)b); break;
    case SYS_chdir: r = sys_chdir_k(a); break;
    case SYS_linkat: r = sys_linkat_k((int)a, b, (int)c, d, e); break;
    case SYS_fchmodat: r = sys_fchmodat_k((int)a, b, c, d); break;
    case SYS_utimensat: r = sys_utimensat_k((int)a, b, c, d); break;
    case SYS_statfs: r = sys_statfs_k(a, b); break;
    case SYS_procinfo: r = sys_procinfo_k(a, b); break;
    case SYS_openat: r = sys_openat_k((int)a, b, c, d); break;
    case SYS_close: r = sys_close_k(a); break;
    case SYS_pipe2: r = sys_pipe2_k(a, b); break;
    case SYS_getdents64: r = sys_getdents_k(a, b, c); break;
    case SYS_lseek: r = sys_lseek_k(a, (int)b, c); break;
    case SYS_read: r = sys_read_k(a, b, c); break;
    case SYS_write: r = sys_write_k(a, b, c); break;
    case SYS_fstatat: r = sys_fstatat_k((int)a, b, c, d); break;
    case SYS_fstat: r = sys_fstat_k(a, b); break;
    case SYS_fsync: r = sys_fsync_k(a); break;
    case SYS_sync: vfs_sync(); r = 0; break;
    case SYS_exit:
    case SYS_exit_group: proc_exit((int)(a & 0xff) << 8); r = 0; break;
    case SYS_nanosleep: r = sys_nanosleep(a, b); break;
    case SYS_clock_gettime: r = sys_clock_gettime(a, b); break;
    case SYS_kill: r = sig_kill((int)a, (int)b); break;
    case SYS_sigaction: r = sys_sigaction_k(a, b, c); break;
    case SYS_sigprocmask: r = sys_sigprocmask_k(a, b, c); break;
    case SYS_sigreturn: r = sys_sigreturn_k(tf); break;
    case SYS_uname: r = sys_uname(a); break;
    case SYS_getpid: r = cur->pid; break;
    case SYS_getppid: r = cur->parent ? cur->parent->pid : 0; break;
    case SYS_socket: r = sys_socket_k(a, b, c); break;
    case SYS_bind: r = sys_bind_k(a, b, c); break;
    case SYS_listen: r = sys_listen_k(a, (int)b); break;
    case SYS_accept: r = sys_accept_k(a, b, c); break;
    case SYS_connect: r = sys_connect_k(a, b, c); break;
    case SYS_getsockname: r = sys_getname_k(a, b, c, 0); break;
    case SYS_getpeername: r = sys_getname_k(a, b, c, 1); break;
    case SYS_sendto: r = sys_sendto_k(a, b, c, d, e, f); break;
    case SYS_recvfrom: r = sys_recvfrom_k(a, b, c, d, e, f); break;
    case SYS_setsockopt: r = sys_setsockopt_k(a, (int)b, (int)c, d, e); break;
    case SYS_getsockopt: r = sys_getsockopt_k(a, (int)b, (int)c, d, e); break;
    case SYS_shutdown: r = sys_shutdown_k(a, (int)b); break;
    case SYS_brk: r = (int)vm_brk(cur->vm, a); break;
    case SYS_munmap: r = sys_munmap(a, b); break;
    case SYS_mmap: r = sys_mmap(a, b, c, d, e, f); break;
    case SYS_execve: r = sys_execve(a, b, c); break;
    case SYS_wait4: r = proc_wait((int)a, b, c); break;
    case SYS_getrandom: r = c & ~3u ? -N2D_EINVAL : random_to_user(a, min_u32(b, 0x7ffff000u)); break;
    case SYS_fork: r = proc_fork(); break;
    case SYS_poll: r = sys_poll_k(a, b, (int)c); break;
    case SYS_reboot: r = sys_reboot(a); break;
    case SYS_shm_create: r = sys_shm_create_k(a); break;
    case SYS_openpty: r = sys_openpty_k(a, b); break;
    default: r = -N2D_ENOSYS; break;
    }
    if (cur->in_sigreturn) cur->in_sigreturn = 0;   /* a0 was restored too */
    else tf->x[R_A0] = (u32)r;
}
