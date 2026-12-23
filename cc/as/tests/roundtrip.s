# Every instruction form ndis can print.
.Lstart:
    lui a0, 0x12345
    auipc a1, 0xfffff
    jal ra, .Lstart
    jalr a2, -4(a3)
    beq a0, a1, .Lstart
    bne a2, a3, .+8
    blt a4, a5, .-4
    bge a6, a7, .Lstart
    bltu s0, s1, .Lstart
    bgeu s2, s3, .Lstart
    lb t0, -2048(sp)
    lh t1, 2047(gp)
    lw t2, 0(tp)
    lbu t3, 1(ra)
    lhu t4, 2(s11)
    sb t5, -1(s10)
    sh t6, 100(s9)
    sw s8, -100(s7)
    addi a0, a1, -1
    slti a0, a1, 2
    sltiu a0, a1, 3
    xori a0, a1, -4
    ori a0, a1, 5
    andi a0, a1, 6
    slli a0, a1, 31
    srli a0, a1, 1
    srai a0, a1, 7
    add a0, a1, a2
    sub s4, s5, s6
    sll a0, a1, a2
    slt a0, a1, a2
    sltu a0, a1, a2
    xor a0, a1, a2
    srl a0, a1, a2
    sra a0, a1, a2
    or a0, a1, a2
    and a0, a1, a2
    mul a0, a1, a2
    mulh a0, a1, a2
    mulhsu a0, a1, a2
    mulhu a0, a1, a2
    div a0, a1, a2
    divu a0, a1, a2
    rem a0, a1, a2
    remu a0, a1, a2
    lr.w a0, (a1)
    lr.w.aq a0, (a1)
    sc.w.rl a0, a2, (a1)
    amoswap.w.aqrl a0, a2, (a1)
    amoadd.w a0, a2, (a1)
    amoxor.w a0, a2, (a1)
    amoand.w a0, a2, (a1)
    amoor.w a0, a2, (a1)
    amomin.w a0, a2, (a1)
    amomax.w a0, a2, (a1)
    amominu.w a0, a2, (a1)
    amomaxu.w a0, a2, (a1)
    csrrw a0, mstatus, a1
    csrrs a0, satp, zero
    csrrc a0, 0x7c0, a1
    csrrwi a0, sie, 31
    csrrsi a0, mip, 1
    csrrci a0, stimecmph, 2
    ecall
    ebreak
    sret
    mret
    wfi
    fence.i
    fence.tso
    unimp
    fence
    fence rw, w
    fence 0, r
    sfence.vma
    sfence.vma a0, a1
    .word 0
    .word 0xffffffff
