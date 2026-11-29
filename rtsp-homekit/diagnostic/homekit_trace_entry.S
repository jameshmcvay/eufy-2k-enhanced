/* Preserve the vendor caller's SP/return PC without copying its arguments. */
.abicalls
.text
.set noreorder
.globl homekit_trace_entry
.hidden homekit_trace_entry
.hidden homekit_trace_with_origin
.type homekit_trace_entry,@function
.ent homekit_trace_entry
homekit_trace_entry:
    addiu $sp,$sp,-32
    sw $ra,28($sp)
    sw $gp,24($sp)
    addiu $a2,$sp,32
    move $a3,$ra
    /* _gp_disp is relative to .cpload, 24 bytes after the entry address. */
    addiu $t9,$t9,24
    .cpload $t9
    lw $t9,%call16(homekit_trace_with_origin)($gp)
    jalr $t9
    nop
    lw $gp,24($sp)
    lw $ra,28($sp)
    jr $ra
    addiu $sp,$sp,32
.end homekit_trace_entry
.size homekit_trace_entry,.-homekit_trace_entry
.section .note.GNU-stack,"",@progbits
