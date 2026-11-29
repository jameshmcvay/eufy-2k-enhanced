.abicalls
.option pic2
.set noreorder
.set noat
.text
.align 2
.globl hevc_nas_key_bridge
.ent hevc_nas_key_bridge
hevc_nas_key_bridge:
    addiu $sp,$sp,-32
    sw $ra,24($sp)
    sw $gp,28($sp)
    lw $a0,0x60($fp)
    lw $a1,0x5c($fp)
    addiu $t9,$t9,%lo(.Lkey_gp-hevc_nas_key_bridge)
.Lkey_gp:
    .cpload $t9
    lw $t9,%call16(hevc_nas_key)($gp)
    jalr $t9
    nop
    sw $v0,0x70($fp)
    lw $ra,24($sp)
    lw $gp,28($sp)
    jr $ra
    addiu $sp,$sp,32
.end hevc_nas_key_bridge
.globl hevc_nas_check_bridge
.ent hevc_nas_check_bridge
hevc_nas_check_bridge:
    addiu $sp,$sp,-32
    sw $ra,24($sp)
    sw $gp,28($sp)
    lw $a0,0x60($fp)
    lw $a1,0x5c($fp)
    addiu $t9,$t9,%lo(.Lcheck_gp-hevc_nas_check_bridge)
.Lcheck_gp:
    .cpload $t9
    lw $t9,%call16(hevc_nas_check)($gp)
    jalr $t9
    nop
    lw $ra,24($sp)
    lw $gp,28($sp)
    jr $ra
    addiu $sp,$sp,32
.end hevc_nas_check_bridge
