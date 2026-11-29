/* Private continuation hook; native FP and SP remain the original worker's. */
.abicalls
.option pic2
.set noreorder
.text
.align 2
.globl home_sender_owned_entry
.hidden home_sender_owned_step
.ent home_sender_owned_entry
home_sender_owned_entry:
 addiu $sp,$sp,-32
 sw $ra,28($sp)
 sw $gp,24($sp)
 sw $fp,20($sp)
 addiu $t9,$t9,%lo(.Lowned_gp-home_sender_owned_entry)
.Lowned_gp:
 .cpload $t9
 lw $t9,%call16(home_sender_owned_step)($gp)
 jalr $t9
 move $a0,$fp
 lw $fp,20($sp)
 lw $gp,24($sp)
 lw $ra,28($sp)
 addiu $sp,$sp,32
 jr $v0
 nop
.end home_sender_owned_entry
.section .note.GNU-stack,"",@progbits
