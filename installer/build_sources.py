"""Content identity for every local input used to construct a firmware image."""
import hashlib
import json
from common import ROOT, require

# Explicit inputs keep unrelated docs/CLI edits from forcing a firmware rebuild.
INPUTS = (
    'installer/build.py', 'installer/host.py', 'installer/build_sources.py', 'installer/common.py',
    'installer/update_policy.py', 'installer/shell_strip.py', 'installer/cloud_policy.py', 'installer/vendor_log.py', 'installer/rtsp_auth_policy.py', 'installer/homekit_refresh.py', 'installer/clock_build.py', 'installer/fdk_headers.py', 'installer/pairing.py',
    *('installer/assets/'+name for name in (
        'onvif_boot.sh', 'localoptions.h', 'start-ssh.sh', 'updater_guard.h',
        'homekit_refresh.h', 'homekit_pairing_words.h', 'local_network.sh', 'owner_updater.sh', 'owner_cloud.sh', 'pushMuxer', 'rtsp-watch.sh', 'time_probe.c', 'local_clock.sh', 'clock_child.c')),
    *('rtsp-homekit/diagnostic/'+name for name in (
        'streaming_profile.py', 'jpeg_native.py', 'audio_driver_policy.py', 'audio_driver_boot.sh',
        'live_patch.c', 'sensor_fps_gateway.h',
        'motion_gate.h', 'motion_cache_start.h', 'audio_pcm_route.h', 'streaming_launch.c',
        'streaming_boot_state.c', 'audio_pcm_route.c', 'camera_load.c',
        'homekit_observe.c', 'flash_readback_paced.c', 'rtsp_pcm_lc.c', 'streaming_boot.sh', 'capture_policy.sh', 'tuning_profile.sh', 'boot_retry.sh',
        'build_jpeg_source2.py','jpeg_source2_module.c','jpeg_source2_bridges.S',
        'jpeg_source2_route.h','jpeg_source2_inspect.c',
        'build_rtsp_startup_auth.py', 'rtsp_startup_auth.c', 'rtsp_startup_auth_config.h',
        'capture_time_probe.c','capture_time_bridge.S','capture_time_loader.h',
        'capture_time_sites.h','capture_time_module.c','build_capture_time_module.py',
        'capture_time_verify.h','capture_time_process.h',
        'fdk-header-manifest.json')),
)


RECORDING_INPUTS = (
    'installer/recording_build.py',
    *('rtsp-homekit/diagnostic/'+name for name in (
        'audio_capture_status.h','audio_capture_sampler.h','audio_capture_tags.h',
        'audio_capture_event.h','audio_capture_cpu.h','audio_capture_priority.h',
        'audio_capture_cursor_module.c','audio_capture_cursor_bridges.S','build_audio_capture_cursor.py','audio_capture_frame.h',
        'build_video_early_release.py','video_early_release.c','video_early_release.S',
        'video_early_release_gate.h','video_early_release_startup.c',
        'audio_dispatch48.c','homekit_talk.c','homekit_talk.h','homekit_talk_platform.c','instant_live.c','instant_live.h','instant_live_platform.c','rtsp_resolution.c','rtsp_resolution.h','nas_audio_clock.c','nas_audio_clock.h','nas_audio_clock_bridge.S','homekit_negotiation_trace.c','homekit_trace_entry.S','plain_sd_gate.h','encoder_buffer_gate.h','audio_frame_clock.h','recording_native.h','audio_startup_trace.h','audio_vendor_bind.h','audio_dispatch_patch.h','detector_audio_gate.h','rtsp_lc48_passthrough.c',
        'audio_stream_gate.sh','rtsp_sequence_wrap.h',
        'audio_ns48_timing.h','audio_ns48_tags.h',
        'hevc_recording_probe.c','hevc_capture_bridge.S','hevc_nas_bridge.S','rtsp_hevc_probe.c','rtsp_hevc_native_put.S')),
    *('rtsp-homekit/streaming/'+name for name in ('hevc_rtp.c','hevc_rtp.h','hevc_rtsp_config.c','hevc_rtsp_config.h','homekit_source_tap.c','homekit_source_tap.h')),
    *('rtsp-homekit/recording/'+name for name in (
        'audio_fanout.c','audio_fanout.h','audio_downsample.c','audio_downsample.h',
        'aac_transport.c','aac_transport.h','aac_provenance.h','recording_ingress.c','recording_ingress.h',
        'recording_delayed.c','recording_delayed.h','audio_hold.c','audio_hold.h','clock_lookahead.c','clock_lookahead.h','capture_clock_window.h',
        'recording_capture.c','recording_capture.h','recording_ipc.c','recording_ipc.h',
        'frame_queue.c','frame_queue.h','h264_dimensions.c','h264_dimensions.h','hevc_config.c','hevc_config.h',
        'mp4_packets.c','mp4_packets.h','plain_mp4.c','plain_mp4.h','recording_memory.h','annexb_scan.h',
        'recording_tool.c','recording_supervise.c','recording_stop.c','recording_launch.c','recording_process.c','recording_drain.c','recording_drain.h','recorder_worker.c','recorder_worker.h',
        'recorder_recovery.c','recorder_recovery.h','recovery_job.c','recovery_job.h','mp4_recovery.c','mp4_recovery.h','mp4_recovery_file.c','mp4_recovery_file.h',
        'recorder_sink.c','retention.c','retention.h','recorder_sink.h','clip_time.h','sd_storage.c','sd_storage.h','mp4_file.c','mp4_file.h')),
    *('rtsp-homekit/research/'+name for name in (
        'audio_capture_cursor.h','audio_rate_audit.py','audio_dma_getter_audit.py')),
)

INPUTS = INPUTS + RECORDING_INPUTS



# The four standard features' research sources are ordinary build inputs.
HOME_READY_INPUTS = ('rtsp-homekit/research/home_sender_ready_profile.py',)
HOME_SENDER_INPUTS = tuple('rtsp-homekit/research/'+name for name in (
    'home_sender_owned.c','home_sender_owned.S','home_sender_take.h',
    'home_sender_owned_module.c','build_home_sender_owned.py'))
RESIDENCY_INPUTS = tuple('rtsp-homekit/research/'+name for name in (
    'audio_residency.h','audio_residency_selection.h','audio_residency_module.c',
    'audio_residency_start.h','build_audio_residency.py'))
INPUTS = INPUTS + HOME_READY_INPUTS + HOME_SENDER_INPUTS + RESIDENCY_INPUTS
FEATURE_ORDER = ('home-positive-ready-v1','home-owned-sender-v1','home-owned-readiness-v2','audio-residency-v1','mp4-clean-cache-v1')
# Part of every image; a request naming only these is an ordinary build. The
# others remain known so that receipts of earlier private builds still read.
STANDARD_FEATURES = ('home-positive-ready-v1','home-owned-readiness-v2','audio-residency-v1','mp4-clean-cache-v1')


def private_features(features):
    return [name for name in features if name not in STANDARD_FEATURES]
def valid_features(features):
    return (isinstance(features,list) and features==[name for name in FEATURE_ORDER if name in features]
            and not {'home-owned-sender-v1','home-owned-readiness-v2'}<=set(features)
            and ('audio-residency-v1' not in features or 'home-owned-readiness-v2' in features))



def snapshot(root=ROOT):
    files={}
    for name in INPUTS:
        path=root/name
        require(path.is_file() and not path.is_symlink(), 'Missing or unsafe firmware source: '+name)
        files[name]=hashlib.sha256(path.read_bytes()).hexdigest()
    digest=hashlib.sha256(json.dumps(files,sort_keys=True,separators=(',',':')).encode()).hexdigest()
    return {'schema':1,'sha256':digest,'files':files,'features':list(STANDARD_FEATURES)}


def experimental(build):
    source=build.get('sources') or {}
    require(isinstance(source,dict),'Invalid saved build source identity.')
    features=source.get('features',[])
    require(valid_features(features),'Unrecognized candidate build features; no automatic rebuild permitted.')
    ready_version=build.get('home_positive_ready_version',0)
    require(type(ready_version) is int and ready_version==int('home-positive-ready-v1' in features),'Home readiness receipt disagrees with its source identity.')
    sender_version=build.get('home_owned_sender_version',0)
    require(type(sender_version) is int and sender_version==(2 if 'home-owned-readiness-v2' in features else int('home-owned-sender-v1' in features)),'Home sender receipt disagrees with its source identity.')
    residency=build.get('audio_residency_version',0)
    require(type(residency) is int and residency==int('audio-residency-v1' in features),'Audio residency receipt disagrees with its source identity.')
    cache=build.get('mp4_clean_cache_version',0)
    require(type(cache) is int and cache==int('mp4-clean-cache-v1' in features),'MP4 cache receipt disagrees with its source identity.')


def current(build):
    experimental(build)
    return build.get('sources') == snapshot()
