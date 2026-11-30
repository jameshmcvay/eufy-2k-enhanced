"""Bounded, metadata-only streaming checks for an enrolled camera."""
import json
import os
import subprocess
import quality
from common import DIAG, Stop, require
from resolution import size
from progress import elapsed_progress


def streaming(target, seconds, *, settings, rtsp, ssh):
    require(type(seconds) is int and 30<=seconds<=3600,'Check duration must be 30..3600 seconds.')
    before=settings(target)
    require(before.get('audio_converter_loaded')=='yes','The live RTSP process is missing its converter. Inspect status before playback testing.')
    module=before.get('rtsp_audio_module','/tmp/eufy-rtsp-pcm-lc-v2.so')
    require(module in ('/tmp/eufy-rtsp-pcm-lc-v2.so','/system/streaming-v1/rtsp-lc48.so','/system/streaming-v1/rtsp-hevc.so'),'Unknown RTSP audio path.')
    high_rate=module!='/tmp/eufy-rtsp-pcm-lc-v2.so'
    audio_command='cat '+('/tmp/eufy-audio48-status.json' if high_rate else '/tmp/eufy-rtsp-pcm-status.json')
    expected_fps=quality.status(target,ssh)['running_frame_rate']
    audio_before=json.loads(ssh(target,audio_command))
    url=rtsp(target,True,True)
    print(f'Checking RTSP video, audio and media frame timing for {seconds} seconds. No media is saved.',flush=True)
    try:
        with elapsed_progress(seconds):
            result=subprocess.run(['node',str(DIAG/'rtsp_decode_watch.js'),str(seconds)],
                input=url.encode(),capture_output=True,timeout=seconds+15,
                env=dict(os.environ,EUFY_CAMERA_HOST=target['host'],EUFY_EXPECTED_FPS=str(expected_fps)))
    except subprocess.TimeoutExpired:raise Stop('Streaming check timed out; no camera setting was changed.') from None
    rows=[json.loads(line) for line in result.stdout.splitlines()]
    final=next((row for row in reversed(rows) if row.get('event')=='finished'),{})
    require(final,'Streaming checker did not return a result. Raw diagnostics withheld.')
    after=settings(target)
    audio_after=json.loads(ssh(target,audio_command))
    after_fps=quality.status(target,ssh)['running_frame_rate']
    same_boot=(isinstance(before.get('boot_id'),str) and bool(before['boot_id']) and
               before['boot_id']!='unknown' and before['boot_id']==after.get('boot_id'))
    same_service=(all(isinstance(before.get(k),str) and before[k].isdecimal() for k in ('rtsp_pid','rtsp_start_ticks')) and
                  before.get('rtsp_pid')==after.get('rtsp_pid') and
                  before.get('rtsp_start_ticks')==after.get('rtsp_start_ticks') and
                  after.get('audio_converter_loaded')=='yes' and after.get('rtsp_audio_module',module)==module)
    counters=('frames','lc48_packets') if high_rate else ('pcm_inputs',)
    errors=('errors',) if high_rate else ('decode_errors','encode_errors','format_errors')
    counters_live=all(type(audio_before.get(k)) is int and type(audio_after.get(k)) is int and
                      0<=audio_before[k]<audio_after[k] for k in counters)
    errors_clear=all(type(audio_after.get(k)) is int and audio_after[k]==0 for k in errors)
    capture_rate_matches=not high_rate or audio_before.get('capture_rate')==audio_after.get('capture_rate')==48000
    audio_live=counters_live and errors_clear and capture_rate_matches
    expected_codec='hevc' if module.endswith('/rtsp-hevc.so') else 'h264'
    # The size the boot gate says this boot serves; it must not change mid-check.
    served=before.get('rtsp_resolution','1080p')
    try:expected_size=list(size(served)[:2]) if served==after.get('rtsp_resolution','1080p') else None
    except Stop:expected_size=None
    expected_rate=48000 if high_rate else 16000
    checks={
        'checker-exit':result.returncode==0,
        'decode':final.get('passed') is True,
        'boot-identity':same_boot,
        'rtsp-process-identity':same_service,
        'audio-counters-advancing':counters_live,
        'audio-encoder-errors-clear':errors_clear,
        'audio-capture-rate':capture_rate_matches,
        'video-format':expected_size is not None and [final.get('video_width'),final.get('video_height')]==expected_size and final.get('video_codec')==expected_codec,
        'audio-format':final.get('audio_rate')==expected_rate,
        'frame-rate-profile':after_fps==expected_fps==final.get('frame_timing',{}).get('expected_fps'),
    }
    failures=[name for name,passed_check in checks.items() if not passed_check]
    # Only named numeric counters are retained. Never include complete camera
    # diagnostics, credentials, stream URLs or player stderr in this report.
    observed_keys=(*counters,*errors,*(['capture_rate'] if high_rate else []))
    observation={name:{k:sample[k] if type(sample.get(k)) is int else None for k in observed_keys}
                 for name,sample in (('before',audio_before),('after',audio_after))}
    passed=not failures
    return {'passed':passed,'failure_reasons':failures,'checker_exit_code':result.returncode,'audio_observation':observation,'same_boot':same_boot,'same_rtsp_process':same_service,'live_audio':audio_live,
            'live_pcm_audio':audio_live and not high_rate,'expected_video_codec':expected_codec,'expected_video_size':expected_size,'expected_audio_rate':expected_rate,
            'expected_frame_rate':expected_fps,
            'steady_media_timing':checks['frame-rate-profile'] and final.get('frame_timing',{}).get('steady_target_fps') is True,
            'bounded_media_timing':checks['frame-rate-profile'] and final.get('frame_timing',{}).get('bounded_target_fps') is True,
            'rtsp':final,'homekit_playback_verified':False,'footage_saved':False,'camera_settings_changed':False}
