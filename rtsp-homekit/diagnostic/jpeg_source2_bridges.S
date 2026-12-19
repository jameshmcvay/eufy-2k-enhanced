/* PIC call-site bridges. All six are installed before native main. */
.abicalls
.option pic2
.set noreorder
.set noat
.text
.align 2
.macro CALL_BEGIN name
.globl \name
.ent \name
\name:
 addiu $sp,$sp,-32
 sw $ra,24($sp)
 sw $gp,28($sp)
 addiu $t9,$t9,%lo(.Lgp_\name-\name)
.Lgp_\name:
 .cpload $t9
.endm
.macro CALL_END name
 lw $gp,28($sp)
 lw $ra,24($sp)
 jr $ra
 addiu $sp,$sp,32
.end \name
.endm
CALL_BEGIN eufy_js_bind_bridge
 lui $a1,0xb4
 addiu $a1,$a1,-0x7ec4
 lw $t9,%call16(eufy_js_bind)($gp)
 jalr $t9
 nop
CALL_END eufy_js_bind_bridge
CALL_BEGIN eufy_js_unbind_bridge
 lui $a1,0xb4
 addiu $a1,$a1,-0x7ec4
 lw $t9,%call16(eufy_js_unbind)($gp)
 jalr $t9
 nop
CALL_END eufy_js_unbind_bridge
CALL_BEGIN eufy_js_register_bridge
 lw $a0,0x74($fp)
 lw $t9,%call16(eufy_js_register)($gp)
 jalr $t9
 lw $a1,0x7c($fp)
CALL_END eufy_js_register_bridge
/* The camera number and the picture queue are in $a0 and $a1 already. */
CALL_BEGIN eufy_js_preview_bridge
 lui $a2,0x4d
 addiu $a2,$a2,-0x2f5c
 lw $t9,%call16(eufy_js_preview)($gp)
 jalr $t9
 lw $a3,0x3c($fp)
CALL_END eufy_js_preview_bridge

/* These replace a branch, not a native function call: preserve all volatile
 * GPRs plus HI/LO from bridge entry. The hook itself replaces T9/RA; $at is
 * assembler scratch and $v0 reproduces native branch output. */
.macro DECISION_BEGIN name,func,offset
.globl \name
.ent \name
\name:
 addiu $sp,$sp,-128
 sw $v0,16($sp)
 sw $v1,20($sp)
 sw $a0,24($sp)
 sw $a1,28($sp)
 sw $a2,32($sp)
 sw $a3,36($sp)
 sw $t0,40($sp)
 sw $t1,44($sp)
 sw $t2,48($sp)
 sw $t3,52($sp)
 sw $t4,56($sp)
 sw $t5,60($sp)
 sw $t6,64($sp)
 sw $t7,68($sp)
 sw $t8,72($sp)
 sw $t9,76($sp)
 sw $gp,80($sp)
 sw $ra,84($sp)
 mfhi $v0
 sw $v0,88($sp)
 mflo $v0
 sw $v0,92($sp)
 addiu $t9,$t9,%lo(.Lgp_\name-\name)
.Lgp_\name:
 .cpload $t9
 lw $t9,%call16(\func)($gp)
 jalr $t9
 lw $a0,\offset($fp)
 sw $v0,100($sp)
 lw $v0,88($sp)
 mthi $v0
 lw $v0,92($sp)
 mtlo $v0
 lw $v1,20($sp)
 lw $a0,24($sp)
 lw $a1,28($sp)
 lw $a2,32($sp)
 lw $a3,36($sp)
 lw $t0,40($sp)
 lw $t1,44($sp)
 lw $t2,48($sp)
 lw $t3,52($sp)
 lw $t4,56($sp)
 lw $t5,60($sp)
 lw $t6,64($sp)
 lw $t7,68($sp)
 lw $t8,72($sp)
 lw $t9,76($sp)
 lw $gp,80($sp)
 lw $ra,84($sp)
 lw $at,100($sp)
.endm
DECISION_BEGIN eufy_js_start_bridge,eufy_js_start,0x44
 beqz $at,.Lcreate
 lw $v0,0x44($fp)
 lui $at,0x60
 ori $at,$at,0xac18
 jr $at
 addiu $sp,$sp,128
.Lcreate:
 addiu $v0,$fp,0x188
 jr $ra
 addiu $sp,$sp,128
.end eufy_js_start_bridge
DECISION_BEGIN eufy_js_stop_bridge,eufy_js_stop,0x34
 beqz $at,.Ldestroy
 lw $v0,0x34($fp)
 lui $at,0x60
 ori $at,$at,0xcb6c
 jr $at
 addiu $sp,$sp,128
.Ldestroy:
 addiu $v0,$fp,0x6c
 jr $ra
 addiu $sp,$sp,128
.end eufy_js_stop_bridge
