.section .text.start
.global _start
_start:
    mov.l stack,r15
    mov.l cache_p2,r0
    jmp @r0
    nop
cache_setup:
    mov.l ccr_addr,r0
    mov.w ccr_value,r1
    mov.l r1,@r0
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    mov.l c_main,r0
    jmp @r0
    nop
.align 2
stack: .long 0x8cfff000
cache_p2: .long cache_setup+0x20000000
ccr_addr: .long 0xff00001c
c_main: .long _c_start
ccr_value: .word 0x090d
