.text
.global _gd_req, _gd_stat, _gd_exec, _gd_init, _gd_type, _gd_drive
_gd_req: bra call_bios
mov #0,r7
_gd_stat: bra call_bios
mov #1,r7
_gd_exec: bra call_bios
mov #2,r7
_gd_init: bra call_bios
mov #3,r7
_gd_drive: bra call_bios
mov #4,r7
_gd_type: mov #10,r7
call_bios:
mov.l bios_addr,r0
mov #0,r6
mov.l @r0,r0
jmp @r0
nop
.align 2
bios_addr: .long 0x8c0000bc
