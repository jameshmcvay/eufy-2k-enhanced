/* Exact native ABI bridges. Fixed-address emulator and PIC constructor builds.
 * The module remains experimental and outside the normal firmware build.
 */
.abicalls
#ifdef CAPTURE_SHARED
.option pic2
#else
.option pic0
#endif
.set noreorder
.set noat
.text
.align 2
.globl eufy_source_bridge
.ent eufy_source_bridge
eufy_source_bridge:
    addiu $sp,$sp,-64
    sw $a0,24($sp)
    sw $a1,28($sp)
    sw $a2,32($sp)
    sw $a3,36($sp)
    sw $t0,40($sp)
    sw $ra,44($sp)
    sw $gp,48($sp)
#ifdef CAPTURE_SHARED
    /* .cpload is after the saved-register prologue: relocate its PC basis. */
    addiu $t9,$t9,%lo(.Lsource_gp-eufy_source_bridge)
.Lsource_gp:
    .cpload $t9
#endif
    move $a0,$t0
    lw $a1,0x84($fp)
    lw $a2,0x88($fp)
    lw $v0,0x70($fp)
    lw $v1,0x74($fp)
    sw $v0,16($sp)
#ifdef CAPTURE_SHARED
    lw $t9,%call16(eufy_capture_select)($gp)
    jalr $t9
#else
    jal eufy_capture_select
#endif
    sw $v1,20($sp)
    sw $v0,96($sp)
    sw $v1,100($sp)
    lw $a0,24($sp)
    lw $a1,28($sp)
    lw $a2,32($sp)
    lw $a3,36($sp)
    lw $t0,40($sp)
    lw $ra,44($sp)
    lw $gp,48($sp)
    jr $ra
    addiu $sp,$sp,64
.end eufy_source_bridge

.globl eufy_wall_bridge
.ent eufy_wall_bridge
eufy_wall_bridge:
    addiu $sp,$sp,-24
    sw $ra,16($sp)
    sw $gp,20($sp)
#ifdef CAPTURE_SHARED
    addiu $t9,$t9,%lo(.Lwall_gp-eufy_wall_bridge)
.Lwall_gp:
    .cpload $t9
#endif
    lw $a0,0x38($fp)
    lw $a1,0x3c($fp)
#ifdef CAPTURE_SHARED
    lw $t9,%call16(eufy_capture_wall)($gp)
    jalr $t9
#else
    jal eufy_capture_wall
#endif
    lw $a2,0x64($fp)
    sw $v0,0x80($fp)
    sw $v1,0x84($fp)
    lw $ra,16($sp)
    lw $gp,20($sp)
    jr $ra
    addiu $sp,$sp,24
.end eufy_wall_bridge

/* Both HomeKit callbacks use the same source/result offsets. */
.globl eufy_home_wall_bridge
.ent eufy_home_wall_bridge
eufy_home_wall_bridge:
    addiu $sp,$sp,-24
    sw $ra,16($sp)
    sw $gp,20($sp)
#ifdef CAPTURE_SHARED
    addiu $t9,$t9,%lo(.Lhome_gp-eufy_home_wall_bridge)
.Lhome_gp:
    .cpload $t9
#endif
    lw $a0,0x48($fp)
    lw $a1,0x4c($fp)
    lui $a2,0x48
#ifdef CAPTURE_SHARED
    lw $t9,%call16(eufy_capture_wall)($gp)
    jalr $t9
#else
    jal eufy_capture_wall
#endif
    ori $a2,$a2,0x746c
    sw $v0,0x80($fp)
    sw $v1,0x84($fp)
    lw $ra,16($sp)
    lw $gp,20($sp)
    jr $ra
    addiu $sp,$sp,24
.end eufy_home_wall_bridge
