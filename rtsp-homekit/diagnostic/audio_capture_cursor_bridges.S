/* Offline candidate: bracket the native read and tag its unchanged timestamp.
 * No constructor or launcher admission. Read wrapper must call native 0x8565e4
 * exactly once, preserve its result, and never read/modify the supplied PCM.
 */
.abicalls
.option pic2
.set noreorder
.set noat
.text
.align 2
.globl eufy_capture_cursor_read_bridge
.ent eufy_capture_cursor_read_bridge
eufy_capture_cursor_read_bridge:
 addiu $sp,$sp,-40
 sw $ra,32($sp)
 sw $gp,36($sp)
 lw $t0,56($sp)
 sw $t0,16($sp)
 addiu $t9,$t9,%lo(.Lread_gp-eufy_capture_cursor_read_bridge)
.Lread_gp:
 .cpload $t9
 move $a1,$s2
 move $a2,$s6
 move $a3,$s3
 lw $t9,%call16(eufy_capture_cursor_read)($gp)
 jalr $t9
 nop
 lw $gp,36($sp)
 lw $ra,32($sp)
 jr $ra
 addiu $sp,$sp,40
.end eufy_capture_cursor_read_bridge

/* Wrapper calls original SDK clock first and returns that exact 64-bit value;
 * side metadata is keyed by node, raw timestamp and delivered byte count.
 * Reproduce the two displaced native instructions before returning. */
.globl eufy_capture_cursor_stamp_bridge
.ent eufy_capture_cursor_stamp_bridge
eufy_capture_cursor_stamp_bridge:
 addiu $sp,$sp,-32
 sw $ra,24($sp)
 sw $gp,28($sp)
 addiu $t9,$t9,%lo(.Lstamp_gp-eufy_capture_cursor_stamp_bridge)
.Lstamp_gp:
 .cpload $t9
 move $a0,$s0
 move $a1,$s1
 move $a2,$s5
 lw $t9,%call16(eufy_capture_cursor_stamp)($gp)
 jalr $t9
 nop
 lui $a1,0x120
 lw $a0,0xeb4($a1)
 lw $gp,28($sp)
 lw $ra,24($sp)
 jr $ra
 addiu $sp,$sp,32
.end eufy_capture_cursor_stamp_bridge
