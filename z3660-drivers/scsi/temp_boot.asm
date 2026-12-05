#NO_APP
	.globl	_rom_header
	.section .diag_data
_rom_header:
	.byte	-112
	.byte	0
	.word	1024
	.word	0
	.word	0
	.word	0
	.skip 4
	.word	19196
	.long	0
	.long	0
	.byte	1
	.byte	37
	.byte	3
	.byte	20
	.long	0
	.long	0
	.long	0
	.ascii "$VER "
	.ascii "z3660_scsi.device\0"
	.ascii "Z3660 SCSI v1.5\0"
	.ascii "dos.library\0"
	.ascii "expansion.library\0"
	.ascii "z3660_scsi.device\0"
	.ascii "ZHD\0"
	.long	0
	.skip 32
	.section .diag_code
	.align	2
	.globl	_diag_entry
_diag_entry:
	move.l (4,sp),a1
	moveq #1,d0
	move.l (8,sp),a0
	move.l d0,(8208,a1)
	move.l (12,sp),(8192,a1)
	move.l a0,(16,a0)
	clr.l (20,a0)
	move.l #45+_rom_header,(28,a0)
	move.l #63+_rom_header,(32,a0)
	move.l #_device_init,(36,a0)
	rts
	.align	2
	.globl	_boot_entry
_boot_entry:
	movem.l a6/a2/d3/d2,-(sp)
	move.l #_rom_header,d0
	clr.w d0
	move.l d0,a0
	moveq #2,d0
	move.l d0,(8208,a0)
	moveq #-96,d3
	clr.l d2
	move.l (20,sp),a2
	move.l #79+_rom_header,d1
#APP
| 98 "bootrom.c" 1
	move.l a2, %a6
	move.l d1, %a0
	move.l d2, %a1
	add.l d3, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	move.l a2,d0
	jne .L6
	movem.l (sp)+,d2/d3/a2/a6
	rts
.L6:
	move.l (26,a2),a1
	movem.l (sp)+,d2/d3/a2/a6
	jmp (a1)
	.text
.LC0:
	.ascii "FileSystem.resource\0"
	.section .text
	.align	2
	.globl	_device_init
_device_init:
	movem.l a6/a4/a3/a2/d5/d4/d3/d2,-(sp)
	move.l #_rom_header,d0
	clr.w d0
	move.l d0,a3
	move.w #184,14676122
	moveq #11,d0
	move.l d0,(8208,a3)
	lea (8192,a3),a2
#APP
| 116 "bootrom.c" 1
	move.l 4, d1
| 0 "" 2
#NO_APP
	moveq #-96,d4
	clr.l d3
	move.l #109+_rom_header,d2
#APP
| 118 "bootrom.c" 1
	move.l d1, %a6
	move.l d2, %a0
	move.l d3, %a1
	add.l d4, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	tst.l d2
	jne .L8
	move.l #262144,a4
	moveq #-59,d3
	not.b d3
#APP
| 122 "bootrom.c" 1
	move.l d1, %a6
	move.l a4, %a0
	move.l d2, %a1
	add.l d3, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	move.l a4,d3
	jne .L25
.L8:
	clr.l d3
	move.l #-552,d4
	move.l #91+_rom_header,d2
#APP
| 130 "bootrom.c" 1
	move.l d1, %a6
	move.l d2, %a0
	move.l d3, %a1
	add.l d4, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	tst.l d2
	jeq .L9
	move.l (8248,a3),d4
	jeq .L10
	move.l (60,a2),a4
	moveq #-113,d5
	not.b d5
	move.w #-36,a3
.L12:
#APP
| 137 "bootrom.c" 1
	move.l d2, %a6
	move.l d4, %a0
	move.l d3, %a1
	add.l d5, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	tst.l d1
	jeq .L12
	move.l d1,(96,a2)
#APP
| 141 "bootrom.c" 1
	move.l d2, %a6
	move.l d1, %a0
	move.l a4, %a1
	add.l a3, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	jra .L12
.L10:
	move.l #-414,d3
#APP
| 145 "bootrom.c" 1
	move.l d1, %a6
	move.l d2, %a0
	move.l d4, %a1
	add.l d3, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
.L9:
	move.l #.LC0,d3
	move.l #-498,d4
	clr.l d2
#APP
| 156 "bootrom.c" 1
	move.l d1, %a6
	move.l d3, %a0
	move.l d2, %a1
	add.l d4, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	tst.l d2
	jne .L13
	move.l #-486,d4
#APP
| 158 "bootrom.c" 1
	move.l d1, %a6
	move.l d3, %a0
	move.l d2, %a1
	add.l d4, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
.L13:
	move.w #-32584,14676122
	moveq #1,d0
	movem.l (sp)+,d2/d3/d4/d5/a2/a3/a4/a6
	rts
.L25:
	move.l a4,(8240,a3)
	moveq #-102,d3
	lea (40,a4),a4
#APP
| 126 "bootrom.c" 1
	move.l d1, %a6
	move.l a4, %a0
	move.l d2, %a1
	add.l d3, %a6
	jsr (%a6)
	
| 0 "" 2
#NO_APP
	jra .L8
