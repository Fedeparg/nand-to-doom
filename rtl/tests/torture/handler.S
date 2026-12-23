# Fixed part of the random programs written by gen.py: set-up, trap handlers, page tables.
#
# Nothing here checks results: the same image runs on two implementations and the traces are compared.
# The handlers only keep the program moving. x26 = LFSR state is reserved to the handlers; x8 and x9 are
# the data pointers of the random code, x31 is saved in mscratch.
#
# Physical layout: 4 MiB of RAM. Virtual: 0x80000000 identity superpage for S, 0x40000000 the same for U,
# 0xc0000000 64 small pages with random permissions onto the data area.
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
2:  ecall                       # the handler starts the first block
    j    2b

    .balign 64
m_trap:
    csrrw x31, mscratch, x31
    sw   x5, 0(x31)
    sw   x6, 4(x31)
    sw   x7, 8(x31)
    sw   x28, 12(x31)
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
    li   x6, 0x202              # SSIP, SEIP
    csrc mip, x6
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
2:  call lfsr
    li   x5, 0x20000            # MPRV off, or the handler itself would be translated
    csrc mstatus, x5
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
    la   x5, blocks
    li   x6, (N_BLOCKS - 1) << 2
    and  x6, x26, x6
    add  x5, x5, x6
    lw   x5, 0(x5)
    sub  x5, x5, x28
    csrw mepc, x5
done:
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
    csrr x5, sepc
    addi x5, x5, 4
    csrw sepc, x5
    csrr x5, sscratch
    sret
s_interrupt:
    csrw sie, zero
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
    .rept 256
    .word 0
    .endr
    .word (0x80000000 >> 2) | 0xdf          # 0x40000000: U superpage DAURWXV
    .rept 255
    .word 0
    .endr
    .word (0x80000000 >> 2) | 0xcf          # 0x80000000: S superpage DARWXV
    .word (0x80000000 >> 2) | 0xcf | 0x400  # misaligned superpage
    .rept 254
    .word 0
    .endr
    .rept 256
    .word 0
    .endr
    .balign 4096
data_leaf:
    .skip 256
    .balign 4096
save:
    .skip 64
    .balign 4096
data:
    .skip 65 * 4096
pte_flags:
    PTE_FLAGS
