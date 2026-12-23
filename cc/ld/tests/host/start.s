# Hand-written units for the host tests: every relocation nas and nld support.
.text
.globl _start
_start:
    lui a0, %hi(word)
    lw a1, %lo(word)(a0)
    sw a1, %lo(word+4)(a0)
1:  auipc a2, %pcrel_hi(far_data)
    addi a2, a2, %pcrel_lo(1b)
    la a3, far_data+8
    lw a4, far_data
    sw a4, far_data+4, t0
    call func
    tail func
    jal func
    j func
    beq a0, a1, func
    la a5, common_sym
    la a6, weak_undefined
    la a7, __bss_start
    la t3, _end
    la t4, __text_start
    la t5, __global_pointer$
    li a0, 0
    li a7, 93
    ecall
.weak weak_undefined
.comm common_sym, 4, 4
.data
.globl word
word:
    .word func, _start+4, far_data-_start, far_data, weak_undefined, common_sym
    .word member_value, _etext, __rodata_start, __data_start, _edata, __init_array_start
