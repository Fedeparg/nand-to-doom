# Fixed part of the random programs written by gen.py: set-up, trap handlers, page tables.
#
# Nothing here checks results: the same image runs on two implementations and the traces are compared.
# The handlers only keep the program moving. x26 = LFSR state is reserved to the handlers; x8 and x9 are
# the data pointers of the random code, x31 is saved in mscratch.
#
# Physical layout: 4 MiB of RAM. Virtual: 0x80000000 identity superpage for S, 0x40000000 the same for U,
# 0xc0000000 64 small pages with random permissions onto the data area, 0xd0000000 sixteen root entries that
# are mostly damaged (values from gen.py), 0x0c000000 and 0x10000000 the devices for S.
#
# The contents of a TLB are not specified, so lock-step needs every change of a PTE to be fenced. `edit` uses
# every fence the specification allows: afterwards, by address or global, or before, while no translation is
# made (M mode, MPRV off). A global one is needed if the old entry pointed to a table.
#define ABUSE_VA 0xd0000000
#define ABUSE_LEAF 0x80300000     /* second-level table, 16 entries used: leaf_slots; gen.py knows these addresses */
#define ABUSE_EXEC 0x80310000     /* two pages of `jalr x0, 0(x1)` */
#define PLIC 0x0c000000
#define CLAIM_M 0x0c200004
#define CLAIM_S 0x0c201004
#define UART 0x10000000
#define FB 0x10012000
#define AUDIO 0x10013000
#define INPUT 0x10014000
#define NET 0x10015000
#define S_ALIAS 0x80000000
#define U_ALIAS 0x40000000
#define DATA_VA 0xc0000000
    .section .text.init
    .globl _start
_start:
    la   x31, save
    csrw mscratch, x31
    la   t0, m_trap
    csrw mtvec, t0
    la   t0, s_trap
    csrw stvec, t0
    li   t0, 0xb1ff & INIT_MEDELEG
    csrw medeleg, t0
    li   t0, INIT_MIDELEG
    csrw mideleg, t0
    li   t0, 7
    csrw mcounteren, t0
    li   t0, INIT_SCOUNTEREN
    csrw scounteren, t0
    li   t0, INIT_STCE
    csrw 0x31a, t0
    la   t0, root
    srli t0, t0, 12
    li   t1, 0x80000000
    or   t0, t0, t1
    csrw satp, t0
    li   x26, INIT_SEED
    li   t0, 0x200bff8
    lw   t1, 0(t0)
    addi t1, t1, 400
    li   t0, 0x2004000
    sw   t1, 0(t0)
    sw   zero, 4(t0)
    la   t0, data_leaf          # link the page tables
    srli t1, t0, 2
    ori  t1, t1, 1
    la   t2, root
    li   t3, 768 * 4
    add  t2, t2, t3
    sw   t1, 0(t2)
    la   t1, data
    srli t1, t1, 2
    la   t2, pte_flags
    li   t3, 64
1:  lbu  t4, 0(t2)
    or   t4, t4, t1
    sw   t4, 0(t0)
    addi t0, t0, 4
    addi t1, t1, 0x400
    addi t2, t2, 1
    addi t3, t3, -1
    bnez t3, 1b
    li   t0, ABUSE_EXEC
    li   t1, ABUSE_EXEC + 0x2000
    li   t2, 0x00008067
3:  sw   t2, 0(t0)
    addi t0, t0, 4
    bltu t0, t1, 3b
    la   t1, root + 832 * 4
    la   t2, leaf_values
    la   t3, root_values
    la   a0, leaf_slots
    li   t4, 16
4:  lhu  t0, 0(a0)
    slli t0, t0, 2
    li   t5, ABUSE_LEAF
    add  t0, t0, t5
    lw   t5, 0(t2)
    sw   t5, 0(t0)
    lw   t5, 0(t3)
    sw   t5, 0(t1)
    addi a0, a0, 2
    addi t1, t1, 4
    addi t2, t2, 4
    addi t3, t3, 4
    addi t4, t4, -1
    bnez t4, 4b
    jal  x28, devices
2:  ecall                       # the handler starts the first block
    j    2b

    .balign 64
m_trap:
    csrrw x31, mscratch, x31
    sw   x5, 0(x31)
    sw   x6, 4(x31)
    sw   x7, 8(x31)
    sw   x28, 12(x31)
    sw   x1, 20(x31)
    call lfsr
    csrr x5, mcause
    bgez x5, exception
    slli x5, x5, 1
    srli x5, x5, 1
    li   x6, 7
    beq  x5, x6, m_timer
    li   x6, 3
    beq  x5, x6, m_soft
    li   x6, 5
    beq  x5, x6, s_timer
    li   x6, 11
    beq  x5, x6, m_external
    li   x6, 9
    beq  x5, x6, s_external
m_clear:
    li   x6, 0x202              # SSIP, SEIP
    csrc mip, x6
    j    done
m_external:
    li   x5, CLAIM_M
    .globl claim_m, claim_ms, claim_s
claim_m:
    lw   x6, 0(x5)
    jal  x28, service
    li   x5, CLAIM_M
    sw   x6, 0(x5)
    j    done
s_external:                     # not delegated: from the PLIC, or from the bit in mip
    li   x5, CLAIM_S
claim_ms:
    lw   x6, 0(x5)
    beqz x6, m_clear
    jal  x28, service
    li   x5, CLAIM_S
    sw   x6, 0(x5)
    j    done
m_timer:
    li   x5, 0x200bff8
    lw   x6, 0(x5)
    andi x7, x26, 1023
    addi x7, x7, 60
    add  x6, x6, x7
    li   x5, 0x2004000
    sw   x6, 0(x5)
    andi x6, x26, 7             # sometimes a preemption: this is what ends endless loops
    beqz x6, new_block
    j    done
m_soft:
    li   x5, 0x2000000
    sw   zero, 0(x5)
    j    done
s_timer:
    csrr x5, time
    andi x6, x26, 511
    addi x6, x6, 80
    add  x5, x5, x6
    csrw 0x14d, x5
    csrw 0x15d, zero
    li   x5, 0x20
    csrc mip, x5
    j    done

exception:
    lw   x6, 16(x31)            # count exceptions; enough = stop
    addi x6, x6, 1
    sw   x6, 16(x31)
    li   x7, MAX_EXCEPTIONS
    bge  x6, x7, stop
    li   x6, 3
    beq  x5, x6, edit
    li   x6, 0x1303             # causes 0, 1, 12 and ecalls from U and S: the pc is no use
    srl  x6, x6, x5
    andi x6, x6, 1
    bnez x6, new_block
    andi x6, x26, 3
    beqz x6, new_block
    csrr x5, mepc
    addi x5, x5, 4
    csrw mepc, x5
    j    done

edit:                           # ebreak: change a PTE of the abused tables and go on
    li   x5, 0x20000
    csrc mstatus, x5
    csrr x5, mepc
    addi x5, x5, 4
    csrw mepc, x5
    call lfsr
    srli x5, x26, 8
    andi x5, x5, 63 << 2
    srli x28, x26, 16
    andi x28, x28, 15
    andi x6, x26, 1
    beqz x6, 3f
    la   x6, root_values
    add  x6, x6, x5
    lw   x7, 0(x6)              # new value
    la   x6, root + 832 * 4
    slli x5, x28, 2
    add  x6, x6, x5
    bltz x26, 4f
    lw   x5, 0(x6)              # old value
    sw   x7, 0(x6)
    andi x7, x5, 1
    beqz x7, 1f
    andi x7, x5, 0xa
    beqz x7, 2f                 # it was a pointer
1:  slli x28, x28, 22
    li   x5, ABUSE_VA | 0x5000
    or   x28, x28, x5
    sfence.vma x28, zero
    j    done
2:  sfence.vma
    j    done
3:  la   x6, leaf_values        # reachable through several root entries: fences are global
    add  x6, x6, x5
    lw   x7, 0(x6)
    la   x6, leaf_slots
    slli x5, x28, 1
    add  x6, x6, x5
    lhu  x5, 0(x6)
    slli x5, x5, 2
    li   x6, ABUSE_LEAF
    add  x6, x6, x5
    bltz x26, 4f
    sw   x7, 0(x6)
    j    2b
4:  sfence.vma
    sw   x7, 0(x6)
    j    done

service:                        # quiet the device of source x6; used by M and S, clobbers x5 x7, returns to x28
    li   x7, 2
    beq  x6, x7, 2f
    li   x7, 3
    beq  x6, x7, 3f
    li   x7, 4
    beq  x6, x7, 4f
    li   x7, 5
    beq  x6, x7, 5f
    li   x5, UART
    lbu  x7, 5(x5)
    lbu  x7, 0(x5)
    jr   x28
2:  li   x5, NET
    lw   x7, 0xc(x5)
    li   x7, NET + 0x1000
    lw   x7, 12(x7)
    sw   zero, 0x10(x5)
    jr   x28
3:  li   x5, INPUT
    lw   x7, 0(x5)
    lw   x7, 4(x5)
    jr   x28
4:  li   x5, AUDIO
    li   x7, 12
1:  sw   x7, 4(x5)
    addi x7, x7, -1
    bnez x7, 1b
    lw   x7, 8(x5)
    jr   x28
5:  li   x5, FB
    lw   x7, 0x14(x5)
    li   x7, 1
    sw   x7, 0x14(x5)
    jr   x28

devices:                        # random PLIC set-up and device interrupt enables; returns to x28
    li   x5, PLIC + 0x2000
    li   x6, -1
    sw   x6, 0(x5)
    sw   x6, 0x80(x5)
    li   x5, CLAIM_M            # a handler may have been abandoned between claim and completion
    .irp src, 2, 3, 4, 5, 10
    li   x6, \src
    sw   x6, 0(x5)
    .endr
    call lfsr
    li   x5, PLIC
    .irp src, 2, 3, 4, 5, 10
    srli x6, x26, 2 * \src
    andi x6, x6, 7
    sw   x6, 4 * \src(x5)
    .endr
    li   x5, PLIC + 0x2000
    call lfsr
    li   x5, PLIC + 0x2000
    li   x7, 0x43c
    and  x6, x26, x7
    sw   x6, 0(x5)
    srli x6, x26, 11
    and  x6, x6, x7
    sw   x6, 0x80(x5)
    li   x5, PLIC + 0x200000
    srli x6, x26, 24
    andi x7, x6, 3
    sw   x7, 0(x5)
    li   x5, PLIC + 0x201000
    srli x6, x26, 27
    andi x7, x6, 3
    sw   x7, 0(x5)
    call lfsr
    srli x6, x26, 7             # each enabled three times out of four
    or   x6, x6, x26
    li   x5, UART
    sb   x6, 1(x5)
    li   x5, INPUT
    srli x6, x6, 1
    sw   x6, 8(x5)
    li   x5, NET
    srli x6, x6, 1
    sw   x6, 0x14(x5)
    li   x5, FB
    srli x6, x6, 1
    sw   x6, 0x10(x5)
    li   x5, AUDIO
    srli x6, x6, 1
    sw   x6, 0x10(x5)
    srli x6, x26, 20
    andi x6, x6, 15
    sw   x6, 0xc(x5)
    li   x6, 11025
    srli x7, x26, 28
    andi x7, x7, 3
    sll  x6, x6, x7
    sw   x6, 0(x5)
    jr   x28

new_block:                      # random block, random mode, random settings, random page permissions
    call lfsr
    li   x5, 0x3ffc
    and  x5, x26, x5
    la   x6, data_leaf          # one PTE changes: flags from the table, page kept
    srli x7, x26, 14
    andi x7, x7, 63 << 2
    add  x6, x6, x7
    lw   x7, 0(x6)
    andi x28, x26, 0xff
    ori  x28, x28, 0x41
    andi x7, x7, ~0x3ff
    or   x7, x7, x28
    li   x5, 0x20000            # MPRV off, or the handler itself would be translated
    csrc mstatus, x5
    slli x5, x26, 5
    bltz x5, 3f
    sw   x7, 0(x6)
    srli x7, x26, 5
    andi x7, x7, 1
    beqz x7, 1f
    sfence.vma
    j    2f
1:  slli x6, x6, 10            # flush by address: the page of that PTE
    li   x7, 0x3f000
    and  x6, x6, x7
    li   x7, DATA_VA
    or   x6, x6, x7
    sfence.vma x6, zero
    j    2f
3:  sfence.vma                 # nothing is cached, nothing translates before the store
    sw   x7, 0(x6)
2:  call lfsr
    andi x5, x26, 3
    bnez x5, 1f
    jal  x28, devices
    call lfsr
    li   x5, 0x222
    and  x5, x5, x26
    csrw mideleg, x5
1:  call lfsr
    csrr x5, time               # the S timer, if STCE is on
    andi x6, x26, 1023
    add  x5, x5, x6
    csrw 0x14d, x5
    csrw 0x15d, zero
    call lfsr
    li   x5, 0x000c1800 | 0x0a0 # SUM MXR MPP MPIE SPIE at random
    csrc mstatus, x5
    and  x5, x26, x5
    csrs mstatus, x5
    li   x5, 0x700000           # TVM TW TSR seldom
    csrc mstatus, x5
    srli x6, x26, 3
    and  x6, x6, x26
    and  x5, x6, x5
    csrs mstatus, x5
    csrr x5, medeleg            # the S handler ends in SRET: with TSR its fault must not come back to it
    andi x5, x5, 4
    beqz x5, 1f
    li   x5, 0x400000
    csrc mstatus, x5
1:  call lfsr
    li   x5, 0xaaa
    and  x5, x26, x5
    ori  x5, x5, 0x80           # the timer always wakes a WFI
    csrw mie, x5
    call lfsr
    li   x5, 0x222
    and  x5, x26, x5
    srli x6, x26, 9
    and  x5, x5, x6
    csrw mip, x5
    call lfsr
    csrr x5, mstatus
    srli x5, x5, 11
    andi x5, x5, 3
    li   x28, 0                 # offset from the physical address, per mode
    li   x6, DATA_VA
    li   x7, 3
    bne  x5, x7, 3f
    la   x6, data
    j    4f
3:  bnez x5, 4f
    li   x28, S_ALIAS - U_ALIAS
4:  srli x7, x26, 4
    li   x5, 0x3fffc
    and  x7, x7, x5
    add  x8, x6, x7             # data pointers
    srli x7, x26, 11
    li   x5, 0x3f000
    and  x7, x7, x5
    add  x9, x6, x7
    call lfsr
    bltz x26, 5f                # half of the blocks look at the abused tables
    srli x9, x26, 2
    srli x6, x26, 13
    andi x6, x6, 15 << 1
    la   x7, leaf_slots
    add  x7, x7, x6
    lhu  x7, 0(x7)
    slli x7, x7, 12
    li   x5, 0x03c00ffc
    and  x9, x9, x5
    or   x9, x9, x7
    li   x5, ABUSE_VA
    or   x9, x9, x5
5:  call lfsr
    la   x5, blocks
    li   x6, (N_BLOCKS - 1) << 2
    and  x6, x26, x6
    add  x5, x5, x6
    lw   x5, 0(x5)
    sub  x5, x5, x28
    csrw mepc, x5
done:
    lw   x1, 20(x31)
    lw   x5, 0(x31)
    lw   x6, 4(x31)
    lw   x7, 8(x31)
    lw   x28, 12(x31)
    csrrw x31, mscratch, x31
    mret
stop:
    li   x5, 0x100000
    li   x6, 0x5555
    sw   x6, 0(x5)
5:  j    5b

lfsr:                           # xorshift32; clobbers x5
    slli x5, x26, 13
    xor  x26, x26, x5
    srli x5, x26, 17
    xor  x26, x26, x5
    slli x5, x26, 5
    xor  x26, x26, x5
    ret

    .balign 64
s_trap:                         # delegated traps: skip the instruction, or ask M for a new block
    csrw sscratch, x5
    csrr x5, scause
    bltz x5, s_interrupt
    addi x5, x5, -12
    beqz x5, s_giveup
    addi x5, x5, 11
    beqz x5, s_giveup
    addi x5, x5, 1
    beqz x5, s_giveup
    addi x5, x5, -2
    bnez x5, 1f
    csrr x5, stval              # the word 0: probably lost in an empty page
    beqz x5, s_giveup
1:  csrr x5, sepc
    addi x5, x5, 4
    csrw sepc, x5
    csrr x5, sscratch
    sret
s_interrupt:
    slli x5, x5, 1
    addi x5, x5, -18
    bnez x5, 1f
    la   x5, save_s
    sw   x6, 0(x5)
    sw   x7, 4(x5)
    sw   x28, 8(x5)
    li   x5, CLAIM_S
claim_s:
    lw   x6, 0(x5)
    beqz x6, 2f                 # only the bit in mip, which S cannot clear
    jal  x28, service
    li   x5, CLAIM_S
    sw   x6, 0(x5)
    j    3f
2:  csrw sie, zero
3:  la   x5, save_s
    lw   x6, 0(x5)
    lw   x7, 4(x5)
    lw   x28, 8(x5)
    csrr x5, sscratch
    sret
1:  csrw sie, zero
    csrr x5, sscratch
    sret
s_giveup:
    csrr x5, stval
    ecall
    csrr x5, sscratch
    sret

    .data
    .balign 4096
root:
    .org root + 4 * 48
    .word (PLIC >> 2) | 0xc7
    .org root + 4 * 64
    .word (UART >> 2) | 0xc7
    .org root + 4 * 256
    .word (0x80000000 >> 2) | 0xdf          # 0x40000000: U superpage DAURWXV
    .org root + 4 * 512
    .word (0x80000000 >> 2) | 0xcf          # 0x80000000: S superpage DARWXV
    .word (0x80000000 >> 2) | 0xcf | 0x400  # misaligned superpage
    .org root + 4096
data_leaf:
    .skip 256
    .balign 4096
save:
    .skip 64
save_s:
    .skip 64
    .balign 4096
data:
    .skip 65 * 4096
pte_flags:
    PTE_FLAGS
    .balign 4
root_values:
    ROOT_VALUES
leaf_values:
    LEAF_VALUES
leaf_slots:
    LEAF_SLOTS
