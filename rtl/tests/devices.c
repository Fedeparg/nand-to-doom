/* Exercises every N2D device of the chip from M mode. Run with the events of devices.events and a disk of
   at least 8 sectors whose word i is i * 0x01010101 + 7. Halts with the failing line number. */
#include "../../include/n2d/defs.h"

typedef unsigned u32;
#define REG(a) (*(volatile u32 *)(a))
#define REG8(a) (*(volatile unsigned char *)(a))
#define CHECK(c) do { if (!(c)) finish(__LINE__); } while (0)
#define csrr(name) ({ u32 v_; __asm__ volatile("csrr %0, " #name : "=r"(v_)); v_; })
#define csrw(name, v) __asm__ volatile("csrw " #name ", %0" :: "r"(v))
#define csrs(name, v) __asm__ volatile("csrs " #name ", %0" :: "r"(v))
#define csrc(name, v) __asm__ volatile("csrc " #name ", %0" :: "r"(v))
#define wfi() __asm__ volatile("wfi")

void finish(int code);

static volatile u32 faults, last_cause, irqs[32], timer_irqs, soft_irqs, input_words[8], n_input;
static volatile unsigned char line[64];
static volatile u32 n_line;

u32 trap(u32 cause, u32 epc)
{
    last_cause = cause;
    if (cause == 0x8000000bu) {
        u32 src = REG(N2D_PLIC_BASE + 0x200004);
        irqs[src]++;
        if (src == N2D_IRQ_FB)
            REG(N2D_FB_BASE + N2D_FB_VBL_STATUS) = 1;
        else if (src == N2D_IRQ_INPUT)
            input_words[n_input++ & 7] = REG(N2D_INPUT_BASE + N2D_INPUT_POP);
        else if (src == N2D_IRQ_UART)
            line[n_line++ & 63] = REG8(N2D_UART_BASE);
        else if (src == N2D_IRQ_AUDIO)
            REG(N2D_AUDIO_BASE + N2D_AUDIO_CTRL) = 0;
        else if (src == N2D_IRQ_NET)
            REG(N2D_NET_BASE + N2D_NET_CTRL) = 0;
        REG(N2D_PLIC_BASE + 0x200004) = src;
        return epc;
    }
    if (cause == 0x80000007u) {
        timer_irqs++;
        REG(N2D_CLINT_MTIMECMP + 4) = ~0u;
        return epc;
    }
    if (cause == 0x80000003u) {
        soft_irqs++;
        REG(N2D_CLINT_MSIP) = 0;
        return epc;
    }
    faults++;
    return epc + 4;
}

static void putstr(const char *s) { while (*s) REG8(N2D_UART_BASE) = *s++; }
static u32 now(void) { return REG(N2D_CLINT_MTIME); }

static void enable_irq(int src)
{
    REG(N2D_PLIC_BASE + 4 * src) = 1;
    REG(N2D_PLIC_BASE + 0x2000) |= 1u << src;
}

static void sysinfo(void)
{
    volatile unsigned short *half = (volatile unsigned short *)N2D_SYSINFO_BASE;
    CHECK(REG(N2D_SYSINFO_BASE + N2D_SYSINFO_MAGIC) == N2D_SYSINFO_MAGIC_VALUE);
    CHECK(REG(N2D_SYSINFO_BASE + N2D_SYSINFO_VERSION) == 1);
    CHECK(REG(N2D_SYSINFO_BASE + N2D_SYSINFO_FEATURES) == 31);
    CHECK(REG(N2D_SYSINFO_BASE + N2D_SYSINFO_RTC_LO) == 0x65000000);
    CHECK(REG(N2D_SYSINFO_BASE + 0x100) == 0);
    faults = 0;
    (void)*half;                                   /* halfword access to a word device */
    CHECK(faults == 1 && last_cause == 5 && csrr(mtval) == N2D_SYSINFO_BASE);
    *half = 1;
    CHECK(faults == 2 && last_cause == 7);
    (void)REG(N2D_UART_BASE);                      /* word access to the UART */
    CHECK(faults == 3 && last_cause == 5);
    REG(N2D_ROM_BASE) = 0;                         /* the ROM is read-only */
    CHECK(faults == 4 && last_cause == 7);
    (void)REG(0x40000000);
    CHECK(faults == 5 && last_cause == 5);
    (void)REG(N2D_RAM_BASE + REG(N2D_SYSINFO_BASE + N2D_SYSINFO_RAM_SIZE));
    CHECK(faults == 6);
    (void)REG(N2D_RAM_BASE + REG(N2D_SYSINFO_BASE + N2D_SYSINFO_RAM_SIZE) - 4);
    CHECK(faults == 6);
}

static void blk(void)
{
    u32 i, w = 5 * 128;
    volatile u32 *buf = (volatile u32 *)(N2D_BLK_BASE + N2D_BLK_BUFFER);
    CHECK(REG(N2D_BLK_BASE + N2D_BLK_CAPACITY) >= 8);
    REG(N2D_BLK_BASE + N2D_BLK_SECTOR) = 5;
    REG(N2D_BLK_BASE + N2D_BLK_CMD) = N2D_BLK_CMD_READ;
    CHECK(REG(N2D_BLK_BASE + N2D_BLK_STATUS) == 0);
    for (i = 0; i < 128; i++)
        CHECK(buf[i] == (w + i) * 0x01010101 + 7);
    for (i = 0; i < 128; i++)
        buf[i] = i ^ 0xdeadbeef;
    REG(N2D_BLK_BASE + N2D_BLK_SECTOR) = 2;
    REG(N2D_BLK_BASE + N2D_BLK_CMD) = N2D_BLK_CMD_WRITE;
    REG(N2D_BLK_BASE + N2D_BLK_CMD) = N2D_BLK_CMD_FLUSH;
    REG(N2D_BLK_BASE + N2D_BLK_SECTOR) = 0;
    REG(N2D_BLK_BASE + N2D_BLK_CMD) = N2D_BLK_CMD_READ;
    CHECK(buf[127] == 127 * 0x01010101u + 7);
    REG(N2D_BLK_BASE + N2D_BLK_SECTOR) = 2;
    REG(N2D_BLK_BASE + N2D_BLK_CMD) = N2D_BLK_CMD_READ;
    for (i = 0; i < 128; i++)
        CHECK(buf[i] == (i ^ 0xdeadbeef));
    REG(N2D_BLK_BASE + N2D_BLK_SECTOR) = REG(N2D_BLK_BASE + N2D_BLK_CAPACITY);
    REG(N2D_BLK_BASE + N2D_BLK_CMD) = N2D_BLK_CMD_READ;
    CHECK(REG(N2D_BLK_BASE + N2D_BLK_STATUS) == N2D_BLK_STATUS_ERROR);
    CHECK(buf[3] == (3 ^ 0xdeadbeef));
    REG(N2D_BLK_BASE + N2D_BLK_CMD) = N2D_BLK_CMD_FLUSH;
    CHECK(REG(N2D_BLK_BASE + N2D_BLK_STATUS) == 0);
}

static void clint(void)
{
    u32 a, b, t;
    __asm__ volatile("csrr %0, time\n nop\n nop\n csrr %1, time" : "=&r"(a), "=&r"(b));
    CHECK(b - a == 3);                             /* one tick per instruction */
    REG(N2D_CLINT_MSIP) = 1;
    csrw(mie, 0x888);
    csrs(mstatus, 8);
    CHECK(soft_irqs == 1);
    t = now() + 5000;
    REG(N2D_CLINT_MTIMECMP) = t;
    REG(N2D_CLINT_MTIMECMP + 4) = 0;
    while (timer_irqs == 0)
        wfi();
    a = now();
    CHECK(a - t < 100);                            /* the wait ended on time, idle clocks included */
    REG(N2D_CLINT_MTIME) = 0;                      /* read-only */
    CHECK(now() > a);
}

static void fb(void)
{
    volatile u32 *px = (volatile u32 *)N2D_FBMEM_BASE;
    u32 i, seq = REG(N2D_FB_BASE + N2D_FB_SEQ), period = REG(N2D_SYSINFO_BASE + N2D_SYSINFO_TIMEBASE_HZ) / 60;
    CHECK(REG(N2D_FB_BASE + N2D_FB_WIDTH) == 640 && REG(N2D_FB_BASE + N2D_FB_HEIGHT) == 480);
    REG(N2D_FB_BASE + N2D_FB_WIDTH) = 13;
    REG(N2D_FB_BASE + N2D_FB_WIDTH) = 1032;
    REG(N2D_FB_BASE + N2D_FB_HEIGHT) = 3;
    CHECK(REG(N2D_FB_BASE + N2D_FB_WIDTH) == 640 && REG(N2D_FB_BASE + N2D_FB_HEIGHT) == 480);
    REG(N2D_FB_BASE + N2D_FB_WIDTH) = 16;
    REG(N2D_FB_BASE + N2D_FB_HEIGHT) = 8;
    for (i = 0; i < 128; i++)
        px[i] = i * 0x010203;
    REG8(N2D_FBMEM_BASE + 1) = 0x55;
    CHECK(px[0] == 0x5500);
    REG(N2D_FB_BASE + N2D_FB_PRESENT) = 1;
    CHECK(REG(N2D_FB_BASE + N2D_FB_SEQ) == seq + 1);
    REG(N2D_FB_BASE + N2D_FB_VBL_STATUS) = 1;
    enable_irq(N2D_IRQ_FB);
    REG(N2D_FB_BASE + N2D_FB_VBL_CTRL) = 1;
    irqs[N2D_IRQ_FB] = 0;
    while (irqs[N2D_IRQ_FB] < 2)
        wfi();
    CHECK(now() % period < 200);
    REG(N2D_FB_BASE + N2D_FB_VBL_CTRL) = 0;
}

static void audio(void)
{
    u32 i, level;
    CHECK(REG(N2D_AUDIO_BASE + N2D_AUDIO_RATE) == 22050);
    REG(N2D_AUDIO_BASE + N2D_AUDIO_RATE) = 12345;
    REG(N2D_AUDIO_BASE + N2D_AUDIO_RATE) = 44100;
    CHECK(REG(N2D_AUDIO_BASE + N2D_AUDIO_RATE) == 44100);
    for (i = 1; i <= 40; i++)
        REG(N2D_AUDIO_BASE + N2D_AUDIO_PUSH) = i * 0x10001;
    level = REG(N2D_AUDIO_BASE + N2D_AUDIO_LEVEL);
    CHECK(level > 20 && level <= 40);
    REG(N2D_AUDIO_BASE + N2D_AUDIO_WATERMARK) = 10;
    enable_irq(N2D_IRQ_AUDIO);
    REG(N2D_AUDIO_BASE + N2D_AUDIO_CTRL) = 1;
    while (!irqs[N2D_IRQ_AUDIO])
        wfi();
    CHECK(REG(N2D_AUDIO_BASE + N2D_AUDIO_LEVEL) == 9);
}

static void input(void)
{
    enable_irq(N2D_IRQ_INPUT);
    enable_irq(N2D_IRQ_UART);
    REG(N2D_INPUT_BASE + N2D_INPUT_CTRL) = 1;
    REG8(N2D_UART_BASE + 1) = 1;
    while (n_input < 3 || n_line < 5)
        wfi();
    CHECK(input_words[0] == 0x01000004 && input_words[1] == 0x02000004 && input_words[2] == 0x03ffe003);
    CHECK(line[0] == 'h' && line[4] == 'o');
    CHECK(REG(N2D_INPUT_BASE + N2D_INPUT_COUNT) == 0 && REG(N2D_INPUT_BASE + N2D_INPUT_POP) == 0);
}

static void net(void)
{
    volatile u32 *tx = (volatile u32 *)(N2D_NET_BASE + N2D_NET_TX_BUF);
    volatile u32 *rx = (volatile u32 *)N2D_NET_RX_BASE;
    u32 i;
    CHECK(REG(N2D_NET_BASE + N2D_NET_MAC_LO) == 0x12005452 && REG(N2D_NET_BASE + N2D_NET_MAC_HI) == 0x5634);
    enable_irq(N2D_IRQ_NET);
    REG(N2D_NET_BASE + N2D_NET_CTRL) = 1;
    while (!irqs[N2D_IRQ_NET])
        wfi();
    CHECK(REG(N2D_NET_BASE + N2D_NET_RX_LEN) == 17);
    CHECK(rx[0] == 0x03020100 && rx[3] == 0x0f0e0d0c && rx[4] == 0x10);
    for (i = 0; i < 5; i++)
        tx[i] = rx[i] + 0x01010101;
    REG(N2D_NET_BASE + N2D_NET_TX_LEN) = 13;       /* refused */
    REG(N2D_NET_BASE + N2D_NET_TX_LEN) = 17;
    REG(N2D_NET_BASE + N2D_NET_RX_ACK) = 1;
    CHECK(REG(N2D_NET_BASE + N2D_NET_RX_LEN) == 14);
    CHECK(rx[0] == 0xa3a2a1a0 && rx[3] == 0x0f0eadac);     /* bytes beyond the frame keep their contents */
    REG(N2D_NET_BASE + N2D_NET_RX_ACK) = 1;
    CHECK(REG(N2D_NET_BASE + N2D_NET_RX_LEN) == 0);
}

int main(void)
{
    sysinfo();
    blk();
    clint();
    fb();
    audio();
    input();
    net();
    putstr("devices ok\n");
    return 0;
}
