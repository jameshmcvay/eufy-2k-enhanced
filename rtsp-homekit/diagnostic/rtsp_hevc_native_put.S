.abicalls
.option pic2
.set noreorder
.set noat
.text
.align 2
/* Replay the guarded native entry prologue, then continue after our hook.
 * This is a function call, not a linked middle-function interception. Keep
 * the caller return address and native argument home slots unchanged. */
.globl rtsp_hevc_native_put
.ent rtsp_hevc_native_put
rtsp_hevc_native_put:
    addiu $sp,$sp,-0x60
    sw $ra,0x5c($sp)
    sw $fp,0x58($sp)
    move $fp,$sp
    lui $t9,0x41
    ori $t9,$t9,0xe130
    jr $t9
    nop
.end rtsp_hevc_native_put
