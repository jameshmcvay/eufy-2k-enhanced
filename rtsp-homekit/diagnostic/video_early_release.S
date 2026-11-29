/* Offline fixed-address experiment, never installed by the build script.
 * Main RTSP dispatcher only. Its original timestamp read/stores precede the
 * early release; the late bridge resumes at the original post-release branch.
 */
.abicalls
#ifdef EARLY_SHARED
.option pic2
#else
.option pic0
#endif
.set noreorder
.text
.align 2
.globl eufy_early_clock_bridge
.ent eufy_early_clock_bridge
eufy_early_clock_bridge:
    addiu $sp,$sp,-32
    sw $ra,24($sp)
    sw $gp,28($sp)
#ifdef EARLY_SHARED
    addiu $t9,$t9,%lo(.Learly_clock_gp-eufy_early_clock_bridge)
.Learly_clock_gp:
    .cpload $t9
    sw $gp,20($sp)
    lui $t9,0x83
    ori $t9,$t9,0x2950
    jalr $t9
#else
    jal 0x832950
#endif
    nop
    sw $v0,0x70($fp)
    sw $v1,0x74($fp)
#ifdef EARLY_SHARED
    lw $gp,20($sp)
    lw $t9,%call16(eufy_early_prepare)($gp)
    jalr $t9
#else
    jal eufy_early_prepare
#endif
    move $a0,$fp
    lw $ra,24($sp)
    lw $gp,28($sp)
    jr $ra
    addiu $sp,$sp,32
.end eufy_early_clock_bridge

.globl eufy_early_finish_bridge
.ent eufy_early_finish_bridge
eufy_early_finish_bridge:
    addiu $sp,$sp,-32
    sw $gp,28($sp)
#ifdef EARLY_SHARED
    addiu $t9,$t9,%lo(.Learly_finish_gp-eufy_early_finish_bridge)
.Learly_finish_gp:
    .cpload $t9
    lw $t9,%call16(eufy_early_finish)($gp)
    jalr $t9
#else
    jal eufy_early_finish
#endif
    move $a0,$fp
    lw $gp,28($sp)
    addiu $sp,$sp,32
    lui $t9,0x60
    ori $t9,$t9,0xdc70
    jr $t9
    nop
.end eufy_early_finish_bridge
