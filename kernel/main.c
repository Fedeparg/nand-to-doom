/* Boot sequence in S mode. */
#include "kernel.h"
#include "proc.h"
#include "vfs.h"
#include "vm.h"

struct machine machine;

extern char _end[];
void console_use_paging(void);
void console_init(void);
void console_register(void);
void memdev_register(void);
void n2ddev_register(void);
void n2net_start(void);                 /* n2net_glue.c */
struct super *n2fs_probe(void);         /* n2fs_glue.c, or n2fs_none.c without fs/ */

#define QEMU_VIRT_HZ 10000000u
#define DEFAULT_EPOCH 0x65000000u

static void make_dir(const char *path)
{
    struct inode *ip;
    int r = vfs_create_path(path, N2D_S_IFDIR | 0755, &ip);
    if (r == 0) inode_put(ip);
    else if (r != -N2D_EEXIST) panic("cannot create %s: %d", path, r);
}

static void root_from_initrd(void)
{
    int r = vfs_mount("/", ramfs_create());
    if (r < 0) panic("cannot mount the root: %d", r);
    initrd_unpack();
}

/* A disk file system with a /bin/init is the root. Otherwise the root is a
 * ramfs filled from the initrd, and a disk file system, if any, goes to /mnt. */
static void mount_root(void)
{
    struct super *disk = n2fs_probe();
    struct inode *ip;
    int r;

    if (disk) {
        r = vfs_mount("/", disk);
        if (r < 0) panic("cannot mount the disk: %d", r);
        r = path_lookup(NULL, "/bin/init", &ip);
        if (r == 0) {
            inode_put(ip);
            kprintf("root: disk\n");
        } else {
            vfs_unmount_root();
            root_from_initrd();
            make_dir("/mnt");
            r = vfs_mount("/mnt", disk);
            if (r < 0) panic("cannot mount /mnt: %d", r);
            kprintf("root: initrd, disk on /mnt\n");
        }
    } else {
        root_from_initrd();
    }
    make_dir("/dev");
    make_dir("/tmp");
    r = vfs_mount("/dev", devfs_create());
    if (r < 0) panic("cannot mount /dev: %d", r);
}

static void main_on_kstack(void)
{
    trap_init();
    kprintf("paging on, %u KiB free\n", page_free_count() * 4);
    irq_init();
    time_init();
    console_init();
    console_register();
    memdev_register();
    n2ddev_register();
    random_stir((u32)machine.rtc_boot);
    n2net_start();
    mount_root();
    proc_start_init();
}

/* Called from entry.S on the boot stack, paging off. */
void kernel_start(u32 magic)
{
    u32 top;

    machine.n2d = magic == N2D_SYSINFO_MAGIC_VALUE;
    if (machine.n2d) {
        const u32 s = N2D_SYSINFO_BASE;
        machine.ram_size = mmio_r32(s + N2D_SYSINFO_RAM_SIZE);
        machine.hz = mmio_r32(s + N2D_SYSINFO_TIMEBASE_HZ);
        machine.features = mmio_r32(s + N2D_SYSINFO_FEATURES);
        machine.rtc_boot = mmio_r32(s + N2D_SYSINFO_RTC_LO) | ((u64)mmio_r32(s + N2D_SYSINFO_RTC_HI) << 32);
    } else {
        machine.ram_size = N2D_RAM_SIZE_DEFAULT;
        machine.hz = QEMU_VIRT_HZ;
        machine.rtc_boot = DEFAULT_EPOCH;
    }
    kprintf("\nN2D kernel: %s mode, %u MiB RAM, timebase %u Hz\n",
            machine.n2d ? "n2d" : "qemu", machine.ram_size >> 20, machine.hz);
    /* The device window follows 1 GiB of identity-mapped RAM. */
    if (machine.ram_size > 0x40000000) machine.ram_size = 0x40000000;
    page_init((u32)_end, N2D_RAM_BASE + machine.ram_size);
    vm_boot_init();
    console_use_paging();
    top = kstack_alloc(0);
    KASSERT(top);
    call_on_stack(top, main_on_kstack);
}
