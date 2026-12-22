.text
.globl func
.type func, @function
func:
    ret
.size func, .-func
.weak word
.data
word:
    .word 111
.comm common_sym, 64, 16
.section .rodata
    .string "read only"
.section .init_array,"aw"
    .word func
.bss
.globl far_data
far_data:
    .zero 4096
