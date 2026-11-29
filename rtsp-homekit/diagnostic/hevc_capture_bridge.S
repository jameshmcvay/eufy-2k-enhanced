.abicalls
.option pic2
.set noreorder
.set noat
.text
.align 2
#ifdef HEVC_720P_TRIAL
/* Before native size classification and FrameSource_SetChnAttr: change the
 * complete channel-zero request, not just encoder metadata. Other channels
 * retain their requested dimensions. Replay all four displaced words. */
.globl hevc_720p_bridge
.ent hevc_720p_bridge
hevc_720p_bridge:
    lw $v0,0x44($fp)
    bnez $v0,1f
    nop
    lw $v0,0x40($fp)
    addiu $v1,$zero,1280
    sw $v1,0($v0)
    addiu $v1,$zero,720
    sw $v1,4($v0)
1:  lw $v0,0x44($fp)
    sll $v1,$v0,3
    lui $v0,0x133
    addiu $v0,$v0,0x6b04
    jr $ra
    nop
.end hevc_720p_bridge
#endif
.globl hevc_select_bridge
.ent hevc_select_bridge
hevc_select_bridge:
    lw $v0,0x40($fp)
    lw $v1,0x18($v0)
    lw $a0,0x44($fp)
    bnez $a0,1f
    nop
    addiu $v1,$zero,1
1:  lui $v0,0xb3
    jr $ra
    nop
.end hevc_select_bridge
#ifdef HEVC_RECORDING_PROBE
/* Private one-boot variant. Only channel0's forthcoming SetDefaultParam
 * arguments change: GOP25, same-scene count1. Native main has not created
 * this channel yet. Home/JPEG and all other registers retain the normal path. */
.globl hevc_gop25_select_bridge
.ent hevc_gop25_select_bridge
hevc_gop25_select_bridge:
    lw $v0,0x40($fp)
    lw $v1,0x18($v0)
    lw $a0,0x44($fp)
    bnez $a0,1f
    nop
    addiu $v1,$zero,25
    sw $v1,0x90($fp)
    addiu $v1,$zero,1
    sw $v1,0x58($fp)
1:  lui $v0,0xb3
    jr $ra
    nop
.end hevc_gop25_select_bridge
/* The native normalizer rounds IDR frequency to whole-second FPS multiples.
 * Its GOP25 request therefore becomes 40 at 20 fps. Replay all four words,
 * then enforce the selected frame count before native validity/coherency
 * checks. Only channel0, HEVC Main, normal GOP, no B/LT/GDR modes qualify.
 * Both reviewed callers pass codec_context+8; channel id is at context+4.
 * The following native branch/delay slot stores v0 as the final GOP length. */
.globl hevc_gop25_normalize_bridge
.ent hevc_gop25_normalize_bridge
hevc_gop25_normalize_bridge:
    teq $v0,$zero,7
    sw $v1,8($s0)
    mflo $a1
    mul $v0,$a1,$v0
    addiu $sp,$sp,-16
    sw $a0,0($sp)
    sw $a1,4($sp)
    lw $a0,-4($s1)
    bnez $a0,2f
    nop
    addiu $a0,$zero,2
    bne $a2,$a0,2f
    nop
    lui $a0,0x100
    ori $a0,$a0,1
    lw $a1,0x1c($s1)
    bne $a1,$a0,2f
    nop
    lhu $a0,6($s0)
    bnez $a0,2f
    nop
    lw $a0,0xc($s0)
    bnez $a0,2f
    nop
    lw $a0,0x10($s0)
    bnez $a0,2f
    nop
    lw $a0,0x14($s0)
    bnez $a0,2f
    nop
    lw $a0,0x18($s0)
    bnez $a0,2f
    nop
    addiu $v0,$zero,25
    sw $v0,8($s0)
2:  lw $a0,0($sp)
    lw $a1,4($sp)
    jr $ra
    addiu $sp,$sp,16
.end hevc_gop25_normalize_bridge
#endif
#ifndef HEVC_RECORDING_PROBE
.globl hevc_stream_bridge
.ent hevc_stream_bridge
hevc_stream_bridge:
    addiu $sp,$sp,-32
    sw $ra,24($sp)
    sw $gp,28($sp)
    move $a0,$v1
    move $a1,$v0
    addiu $a2,$zero,1
    addiu $t9,$t9,%lo(.Lgp-hevc_stream_bridge)
.Lgp:
    .cpload $t9
    lw $t9,%call16(hevc_capture_stream)($gp)
    jalr $t9
    nop
    lw $ra,24($sp)
    lw $gp,28($sp)
    jr $ra
    addiu $sp,$sp,32
.end hevc_stream_bridge
#endif
.globl hevc_jpeg_bridge
.ent hevc_jpeg_bridge
hevc_jpeg_bridge:
    addiu $sp,$sp,-32
    sw $ra,24($sp)
    sw $gp,28($sp)
    lw $a0,0x7c($fp)
    move $a1,$v0
    addiu $a2,$zero,1
    addiu $t9,$t9,%lo(.Ljpeg_gp-hevc_jpeg_bridge)
.Ljpeg_gp:
    .cpload $t9
    lw $t9,%call16(hevc_jpeg_warmup)($gp)
    jalr $t9
    nop
    lw $ra,24($sp)
    lw $gp,28($sp)
    jr $ra
    addiu $sp,$sp,32
.end hevc_jpeg_bridge
