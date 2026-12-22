/* Ethernet driver for the N2D NET device. Idle until a network stack calls
 * netdev_init. */
#include "net_if.h"

static const struct netdev_ops *nd;
static u32 rxbuf[(N2D_NET_MTU_FRAME + 3) / 4], txbuf[(N2D_NET_MTU_FRAME + 3) / 4];

static u32 net_reg(u32 r) { return dev_va(N2D_NET_BASE + r); }

static void net_irq(void)
{
    u32 len, i;
    while ((len = mmio_r32(net_reg(N2D_NET_RX_LEN))) != 0) {
        len = min_u32(len, N2D_NET_MTU_FRAME);
        for (i = 0; i < (len + 3) / 4; i++) rxbuf[i] = mmio_r32(dev_va(N2D_NET_RX_BASE + 4 * i));
        mmio_w32(net_reg(N2D_NET_RX_ACK), 1);
        nd->rx(rxbuf, len);
    }
}

int netdev_init(const struct netdev_ops *ops, u8 mac[6])
{
    u32 lo, hi;
    int i;

    if (!(machine.features & N2D_FEAT_NET)) return -N2D_ENODEV;
    lo = mmio_r32(net_reg(N2D_NET_MAC_LO));
    hi = mmio_r32(net_reg(N2D_NET_MAC_HI));
    for (i = 0; i < 4; i++) mac[i] = (u8)(lo >> (8 * i));
    for (i = 0; i < 2; i++) mac[4 + i] = (u8)(hi >> (8 * i));
    nd = ops;
    irq_register(N2D_IRQ_NET, net_irq);
    mmio_w32(net_reg(N2D_NET_CTRL), 1);
    return 0;
}

void netdev_tx(const void *frame, u32 len)
{
    u32 i;
    if (len < 14 || len > N2D_NET_MTU_FRAME) return;
    txbuf[(len - 1) / 4] = 0;
    memcpy(txbuf, frame, len);
    for (i = 0; i < (len + 3) / 4; i++) mmio_w32(net_reg(N2D_NET_TX_BUF + 4 * i), txbuf[i]);
    mmio_w32(net_reg(N2D_NET_TX_LEN), len);
}
