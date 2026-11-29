.abicalls
.option pic2
.set noreorder
.set noat
.text
.align 2
.globl nas_audio_clock_bridge
.ent nas_audio_clock_bridge
nas_audio_clock_bridge:
    addiu $sp,$sp,-32
    sw $ra,24($sp)
    sw $gp,28($sp)
    lw $a0,0x54($fp)
    move $a2,$zero
    move $a3,$zero
    lui $t0,0x5b
    ori $t0,$t0,0xc988
    bne $a0,$t0,.Lclock_call
    nop
    lw $t0,0x50($fp)
    lw $a2,0x30($t0)
    lw $a3,0x34($t0)
.Lclock_call:
    addiu $t9,$t9,%lo(.Lclock_gp-nas_audio_clock_bridge)
.Lclock_gp:
    .cpload $t9
    lw $t9,%call16(nas_audio_clock)($gp)
    jalr $t9
    nop
    lw $ra,24($sp)
    lw $gp,28($sp)
    jr $ra
    addiu $sp,$sp,32
.end nas_audio_clock_bridge
