"""Build optional shared high-rate audio and plain MP4 recording components.

Packaging keeps native recording and normal audio as the default. Owners select
plain recording through the CLI after installation.
"""
import shutil
from common import DIAG,run,require,sha

COMPACT_PCM_SHA='9826b733b07212216b40aa6fc8cdf6243a0c127feb7f368e502dacd63f537b75'

def install(package,zig,compiler,headers,codec,*,stock,work):
    from build_capture_time_module import elf_symbols,verify_layout
    from build_audio_capture_cursor import build as build_cursor
    build_cursor(stock,stock.parent.parent/'lib/audio.ko',work/'audio-cursor',zig,event_log=True,cpu_log=True,capture_nice=True)
    # Preserve the tested capture-only priority and bounded metadata logs.
    (package/'capture-priority-version').write_text('1\n')
    (package/'capture-priority-version').chmod(0o644)
    shutil.copyfile(work/'audio-cursor/audio-capture-cursor.so',package/'audio-capture-cursor.so')
    (package/'audio-capture-cursor.so').chmod(0o644)
    # The measured early-release experiment did not improve overall cadence.
    # Keep its source/fixtures, but do not ship its unused module or opt-in
    # marker. The boot gate rejects requests without that versioned package.
    # Same RTSP C implementation and vendor codec, but omit unused exported
    # compiler-runtime functions. Pin the reviewed constructor/parser artifact;
    # packaging is not a substitute for native audio and camera acceptance.
    # This recovers image space without dropping independent recovery.
    rtsp=package/'rtsp_pcm_lc_v2.so';allowed_imports,_=elf_symbols(rtsp.read_bytes())
    exports_map=package.parent/'rtsp-private-exports.map'
    exports_map.write_text('{ global: rtsp_lc_init; local: *; };\n')
    run([zig,'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float',
         '-shared','-fPIC','-nostdlib','-Os','-Wall','-Wextra','-Werror',
         '-Wl,--build-id=none,-Bsymbolic,--gc-sections,--version-script='+str(exports_map),
         '-ffunction-sections','-fdata-sections','-s','-isystem',headers,
         DIAG/'rtsp_pcm_lc.c',codec,'-o',rtsp])
    imports,exports=elf_symbols(rtsp.read_bytes())
    require(imports<=allowed_imports and set(exports)=={'rtsp_lc_init'},'Unexpected compact RTSP module ABI.')
    verify_layout(rtsp.read_bytes(),exports,'rtsp_lc_init')
    require(sha(rtsp)==COMPACT_PCM_SHA,'Compact RTSP module differs from the reviewed artifact.')
    exports_map.unlink();rtsp.chmod(0o644)

    build_recorder_and_codecs(package,zig,compiler,headers)
    (package/'video-codec-version').write_text('1\n');(package/'video-codec-version').chmod(0o644)
    shutil.copyfile(DIAG/'audio_stream_gate.sh',package/'audio-stream-gate.sh')
    (package/'audio-stream-gate.sh').chmod(0o755)
    run(['sh','-n',package/'audio-stream-gate.sh'])
    (package/'recording-version').write_text('1\n');(package/'recording-version').chmod(0o644)
    (package/'audio-capture-version').write_text('1\n');(package/'audio-capture-version').chmod(0o644)
    (package/'storage-recovery-version').write_text('1\n');(package/'storage-recovery-version').chmod(0o644)
    (package/'recording-storage-wait-version').write_text('1\n');(package/'recording-storage-wait-version').chmod(0o644)
    (package/'retention-version').write_text('1\n');(package/'retention-version').chmod(0o644)
    (package/'recording-clips-version').write_text('1\n');(package/'recording-clips-version').chmod(0o644)
    (package/'audio-stream-version').write_text('3\n');(package/'audio-stream-version').chmod(0o644)
    (package/'talk-version').write_text('1\n');(package/'talk-version').chmod(0o644)
    (package/'resolution-version').write_text('1\n');(package/'resolution-version').chmod(0o644)
    (package/'pairing-version').write_text('1\n');(package/'pairing-version').chmod(0o644)


def build_recorder_and_codecs(package,zig,compiler,headers):
    """Compile the recorder endpoints and their streaming codecs into a staging directory."""
    from build_capture_time_module import elf_symbols,verify_layout
    recording=DIAG.parent/'recording'
    sources=('recording_tool.c','recording_ipc.c','hevc_config.c','frame_queue.c','h264_dimensions.c',
             'recording_drain.c','recorder_worker.c','recorder_sink.c','recorder_recovery.c','recovery_job.c','mp4_recovery.c','mp4_recovery_file.c','retention.c','sd_storage.c','plain_mp4.c','mp4_file.c')
    cache_flags=['-DEUFY_MP4_DROP_CLEAN']
    run(compiler+cache_flags+['-Oz','-flto','-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                  '-I',recording,*[recording/x for x in sources],'-o',package/'recording-tool'])
    (package/'recording-tool').chmod(0o755)
    # The HEVC server shares the tested LC48 adapter; only its own constructor runs.
    rtsp_audio=package.parent/'rtsp-hevc-audio.c'
    audio_source=(DIAG/'rtsp_lc48_passthrough.c').read_text()
    declaration='__attribute__((constructor)) void rtsp_lc48_init'
    require(audio_source.count(declaration)==1,'RTSP audio constructor changed.')
    rtsp_audio.write_text(audio_source.replace(declaration,'void rtsp_lc48_init'))
    for name,constructor,sources,exports in (
        ('audio-dispatch48.so','audio_dispatch48_init',
         [DIAG/'audio_dispatch48.c',DIAG/'homekit_talk.c',DIAG/'homekit_talk_platform.c',DIAG/'rtsp_resolution.c',DIAG/'nas_audio_clock.c',DIAG/'nas_audio_clock_bridge.S',DIAG.parent/'streaming/homekit_source_tap.c',DIAG/'hevc_recording_probe.c',DIAG/'hevc_capture_bridge.S',DIAG/'hevc_nas_bridge.S',DIAG.parent/'streaming/hevc_rtp.c',DIAG/'homekit_negotiation_trace.c',DIAG/'homekit_trace_entry.S',*[recording/x for x in ('audio_fanout.c','audio_downsample.c','aac_transport.c',
          'recording_delayed.c','audio_hold.c','clock_lookahead.c','recording_ingress.c','recording_capture.c','recording_ipc.c','hevc_config.c','frame_queue.c','h264_dimensions.c','mp4_packets.c','plain_mp4.c')]],
         ['audio_dispatch48_init','audio_dispatch48','hkst_bind','hkst_stop','hkst_retire','hkst_active']),
        ('rtsp-hevc.so','rtsp_hevc_init',[DIAG/'rtsp_hevc_probe.c',DIAG/'rtsp_hevc_native_put.S',rtsp_audio,DIAG.parent/'streaming/hevc_rtp.c',DIAG.parent/'streaming/hevc_rtsp_config.c',recording/'hevc_config.c',recording/'aac_transport.c'],['rtsp_hevc_init']),
        ('rtsp-lc48.so','rtsp_lc48_init',[DIAG/'rtsp_lc48_passthrough.c',recording/'aac_transport.c'],['rtsp_lc48_init'])):
        exports_map=package.parent/(name+'.map')
        exports_map.write_text('{ global: '+'; '.join(exports)+'; local: *; };\n')
        output=package/name
        # Reduce the expanded dispatcher without altering either RTSP server's
        # binary while its independent startup investigation remains open.
        optimization=['-flto'] if name=='audio-dispatch48.so' else []
        if name=='audio-dispatch48.so':optimization+=['-DHOME_SENDER_OWNED_TRIAL=2','-DAUDIO_RESIDENCY_TRIAL=1']
        # Static MIPS debug records are not loaded by the camera. Discard them
        # only from our dispatcher; retain ABI flags and runtime unwind tables.
        # The pinned build was checked to preserve every allocated section.
        metadata_script=package.parent/'audio-metadata-discard.ld'
        if name=='audio-dispatch48.so':
            metadata_script.write_text('SECTIONS { /DISCARD/ : { *(.pdr) *(.comment) *(.mdebug.abi32) } } INSERT AFTER .bss;\n')
            optimization+=['-Wl,-T,'+str(metadata_script)]
        run([zig,'cc',*optimization,'-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float',
             '-G0','-fno-builtin','-DEUFY_HEVC_SUPPORT','-DHEVC_RTSP_PROBE','-DHEVC_RECORDING_PROBE','-I',DIAG,'-shared','-fPIC','-nostdlib','-Os','-Wall','-Wextra','-Werror',
             '-fno-stack-protector','-ffunction-sections','-fdata-sections','-s',
             '-Wl,--build-id=none,-Bsymbolic,-z,now,--gc-sections,--version-script='+str(exports_map),
             '-isystem',headers,*sources,'-o',output])
        imports,actual_exports=elf_symbols(output.read_bytes())
        allowed={'_exit','getenv','strcmp','readlink','memcmp','memcpy','memmove','memset','memchr',
                 'mprotect','cacheflush','mmap','snprintf','open','write','close','lseek','fsync',
                 'fopen','fgets','fclose','sscanf','dlopen','dlsym','dladdr','dlclose','dlerror','printf','fflush','malloc','free','munmap','clock_gettime','read'}
        if name=='rtsp-hevc.so':allowed|={'pthread_mutex_init','pthread_mutex_lock','pthread_mutex_unlock'}
        require(imports<=allowed and set(actual_exports)==set(exports),'Unexpected high-rate module ABI.')
        verify_layout(output.read_bytes(),actual_exports,constructor)
        exports_map.unlink();output.chmod(0o644)
        if name=='audio-dispatch48.so':metadata_script.unlink()
    rtsp_audio.unlink()
