# _start for the test programs: argc/argv per the ABI, then exit(main()).
.section .text
.globl _start
.type _start, @function
_start:
    lw a0, 0(sp)
    addi a1, sp, 4
    call main
    tail sys_exit
.size _start, .-_start

.globl sys_exit
.type sys_exit, @function
sys_exit:
    li a7, 93
    ecall
1:  j 1b
.size sys_exit, .-sys_exit

.globl sys_write
.type sys_write, @function
sys_write:
    li a7, 64
    ecall
    ret
.size sys_write, .-sys_write
