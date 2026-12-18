"""Recording status and next-boot settings; streaming health is not storage health."""
import json
from common import require, Stop

COMMAND="""printf 'storage_recovery_version='; cat /system/streaming-v1/storage-recovery-version 2>/dev/null || echo absent
printf 'version='; cat /system/streaming-v1/recording-version 2>/dev/null || echo absent
printf 'retention_version='; cat /system/streaming-v1/retention-version 2>/dev/null || echo absent
printf 'retention='; if test -L /data/eufy-streaming/recording-retention; then echo invalid; elif test -f /data/eufy-streaming/recording-retention; then cat /data/eufy-streaming/recording-retention; else echo off; fi
printf 'retention_runtime='; cat /tmp/eufy-streaming/recording-retention 2>/dev/null || echo off
printf 'clips_version='; cat /system/streaming-v1/recording-clips-version 2>/dev/null || echo absent
printf 'clips='; if test -L /data/eufy-streaming/recording-clips; then echo invalid; elif test -f /data/eufy-streaming/recording-clips; then cat /data/eufy-streaming/recording-clips; else echo continuous; fi
printf 'clips_runtime='; cat /tmp/eufy-streaming/recording-clips 2>/dev/null || echo continuous
printf 'configured='; if test -L /data/eufy-streaming/recording-mode; then echo invalid; elif test -f /data/eufy-streaming/recording-mode; then cat /data/eufy-streaming/recording-mode; else echo native; fi
printf 'persistent='; if test -f /tmp/eufy-streaming/recording-persistent; then echo yes; else echo no; fi
printf 'fallback='; if test -e /tmp/eufy-streaming/recording-fallback; then echo yes; else echo no; fi
printf 'mode='; cat /tmp/eufy-streaming/audio-stream-mode 2>/dev/null || echo off
printf 'mounted='; awk '$1=="/dev/mmcblk0p1" && $2=="/media/mmcblk0p1" && $3=="ext4" {found=1} END {print found ? "yes" : "no"}' /proc/mounts
printf 'audio='
file=/tmp/eufy-audio48-status.json
if test -f "$file" && test ! -L "$file" && test "$(wc -c < "$file")" -le 4096; then cat "$file"; else echo; fi
printf 'now='; date +%s
printf 'written='; stat -c %Y "$file" 2>/dev/null || echo absent
"""
STATES={0:'unavailable',1:'starting',2:'running',3:'stopping',4:'stopped',5:'failed',6:'waiting'}
VIDEO_FAILURES={1:'invalid-input',2:'invalid-headers',3:'invalid-configuration',
                4:'conversion-failed',5:'non-increasing-timestamp',6:'timestamp-gap',
                7:'invalid-duration',8:'queue-failed'}
FIELDS=('recording_video_discontinuities','recording_clock_gaps','recording_storage_state','recording_storage_recoveries','recording_storage_discards','recording_worker_stalled','recording_codec','capture_rate','recording_attached','recording_error','recording_worker_state',
        'recording_worker_error','recording_stop_requested','recording_producers_stopped',
        'recording_video_frames','recording_video_seen','recording_tail_packets','recording_discarded_packets','native_sd_blocked','recorder_heartbeat_sample_ms','recorder_heartbeat_seen_ms')
QUEUE_FIELDS=tuple(f'recording_{track}_{counter}' for track in ('video','audio')
                  for counter in ('capacity_events','source_events','rejected_packets','discarded_packets'))
WORKER_FIELDS=tuple('recording_worker_'+counter for counter in
                   ('video_gaps','audio_gaps','audio_boundaries','dropped','held_discards'))


def unique_object(pairs):
    result={}
    for key,value in pairs:
        if key in result:raise ValueError('Duplicate diagnostic field')
        result[key]=value
    return result


def status(target,ssh):
    text=ssh(target,COMMAND)
    require(isinstance(text,str) and len(text)<=8192,'Recording status exceeds its bound.')
    rows={}
    for line in text.splitlines():
        if '=' not in line:continue
        key,value=line.split('=',1)
        require(key not in rows,'Ambiguous recording status.')
        rows[key]=value
    mode=rows.get('mode','unknown')
    require(mode in ('off','stream48','record48','plain48'),'Unknown recording mode; no configuration changed.')
    require(rows.get('mounted') in ('yes','no'),'Missing SD mount status.')
    configured=rows.get('configured','native')
    retention=rows.get('retention','off');runtime_retention=rows.get('retention_runtime','off')
    require(retention in ('off','oldest') and runtime_retention in ('off','oldest'),'Unknown recording retention policy.')
    require(configured in ('native','plain'),'Unknown saved recording format; inspect before changing it.')
    clips=rows.get('clips','continuous');runtime_clips=rows.get('clips_runtime','continuous')
    require(clips in CLIPS and runtime_clips in CLIPS,'Unknown saved clip mode; inspect before changing it.')
    persistent=rows.get('persistent','no')
    require(persistent in ('yes','no') and rows.get('fallback','no') in ('yes','no'),'Unknown recording startup state.')
    result={'supported':rows.get('version')=='1','configured':configured,
            'storage_recovery_supported':rows.get('storage_recovery_version')=='1',
            'retention_supported':rows.get('retention_version')=='1','retention_configured':retention,
            'retention_running':runtime_retention if mode=='plain48' else 'off',
            'clips_supported':rows.get('clips_version')=='1','clips_configured':clips,
            'clips_running':runtime_clips if mode=='plain48' and persistent=='yes' else None,
            'fallback':rows.get('fallback','no')=='yes','persistent':persistent=='yes',
            'camera_changes':False,'format':'native','recorder':'native-managed',
            'card_mounted':rows['mounted']=='yes','temporary_trial':mode!='off' and persistent!='yes',
            'diagnostics_available':False,'queue_diagnostics_available':False,'playback_verified':False}
    if mode not in ('record48','plain48'):return result
    result.update(format='plain' if mode=='plain48' else 'native-and-plain',recorder='unavailable')
    try:raw=json.loads(rows.get('audio',''),object_pairs_hook=unique_object)
    except (ValueError,TypeError):return result # file can be between truncate/write
    if not isinstance(raw,dict):return result
    if any(type(raw.get(k)) is not int or not 0<=raw[k]<=0xffffffff for k in
           ('recording_error','recording_worker_state','recording_attached')):return result
    if result['storage_recovery_supported']:
        if any(type(raw.get(k)) is not int or not 0<=raw[k]<=0xffffffff for k in ('recording_storage_state','recording_storage_recoveries','recording_storage_discards','recording_worker_stalled')):return result
        if raw['recording_storage_state'] not in (0,1,2) or raw['recording_worker_stalled'] not in (0,1):return result
    if raw['recording_worker_state'] not in STATES or raw['recording_attached'] not in (0,1):return result
    details={k:raw[k] for k in FIELDS if type(raw.get(k)) is int and 0<=raw[k]<=0xffffffff}
    result.update(diagnostics_available=True,details=details,
                  recorder='failed' if raw['recording_error'] else STATES[raw['recording_worker_state']])
    # Optional versioned diagnostics: old firmware remains usable. A malformed
    # or partial set is unknown, never a zero-loss report. Counts are since
    # mapping creation, survive worker restart and include control markers.
    if (type(raw.get('recording_queue_diagnostics_version')) is int and
        raw['recording_queue_diagnostics_version']==1 and
        all(type(raw.get(k)) is int and 0<=raw[k]<=0xffffffff for k in QUEUE_FIELDS+WORKER_FIELDS)):
        details.update({k:raw[k] for k in QUEUE_FIELDS+WORKER_FIELDS})
        details['recording_queue_diagnostics_version']=1
        result['queue_diagnostics_available']=True
        # Keyframe/origin drops also occur at startup, and an audio boundary is a
        # clock step kept as a gap in the same file; neither is an interruption.
        # Nonzero historical gaps do not mean currently failed.
        result['recording_interruptions_reported']=any(raw[k] for k in QUEUE_FIELDS+WORKER_FIELDS[:2])
        result['audio_clock_steps']=raw['recording_worker_audio_boundaries']
    motion=[raw.get('recording_motion_'+k) for k in ('count','source','age_ms')]
    if all(type(v) is int and 0<=v<=0xffffffff for v in motion) and motion[1] in (0,1,2):
        result['motion']=motion_report(*motion,rows.get('now'),rows.get('written'))
    reason=raw.get('recording_video_failure')
    times=('recording_video_previous_us','recording_video_observed_us')
    if type(reason) is int and reason in VIDEO_FAILURES and all(
            type(raw.get(k)) is int and 0<=raw[k]<=0xffffffffffffffff for k in times):
        result.update(recorder='failed',video_failure={
            'reason':VIDEO_FAILURES[reason],
            'previous_timestamp_us':raw[times[0]],'observed_timestamp_us':raw[times[1]]})
    if result['recorder'] in ('running','waiting') and result['storage_recovery_supported']:
        if raw['recording_worker_stalled']:result['recorder']='stalled'
        elif raw['recording_storage_state']==2:result['recorder']='waiting-storage'
        elif result['recorder']=='running' and raw['recording_storage_state']!=1:result['recorder']='inconsistent'
        elif result['recorder']=='waiting' and raw['recording_storage_state']!=0:result['recorder']='inconsistent'
    if mode=='plain48' and (type(raw.get('native_sd_blocked')) is not int or raw['native_sd_blocked']!=1):
        result.update(recorder='failed',native_recording_block_verified=False)
    elif mode=='plain48':result['native_recording_block_verified']=True
    if result['recorder']=='running' and (not result['card_mounted'] or not raw['recording_attached']):
        result['recorder']='inconsistent'
    return result


def motion_report(count,source,age_ms,now,written):
    """Last motion as camera wall time: the status write time less how far
    the newest frame was past the last motion frame. Whole-second precision."""
    report={'source':('none','readable','unreadable')[source],'frames':count}
    if count and source==1 and now and written and now.isdigit() and written.isdigit():
        at=int(written)-age_ms//1000
        report.update(last_epoch_s=at,seconds_ago=max(0,int(now)-at))
    return report


CLIPS=('continuous','events')
# What the camera gives up when the vendor recorder writes the card.
NATIVE_CHANGES=('RTSP becomes H.264; the vendor recorder cannot take HEVC',
                '16 kHz audio instead of 48 kHz',
                'the steady20 profile is inactive, so 25 fps with the stock pacing',
                'recordings are in the vendor\'s encrypted format, not MP4')


FALLBACK_HELD=('An earlier boot that did not finish starting is holding the camera in its start-up fallback. '
               'Clear it with profile <camera> retry --apply, then reboot.')
def configure(target,action,ssh,apply=False,retention=None,clips=None):
    require(action in ('status','native','plain'),'Unknown recording action.')
    require(retention is None or (action=='plain' and retention in ('off','oldest')),'Choose plain recording to set retention.')
    require(clips is None or (action=='plain' and clips in CLIPS),'Choose plain recording to set the clip mode.')
    current=status(target,ssh)
    if action=='status':return current
    plan={'action':action,'camera_changes':False,'effective':'next normal reboot',
          'format':action,'audio_capture_rate':48000 if action=='plain' else 16000,
          'existing_recordings_untouched':True,'supported':current['supported']}
    if retention is not None:
        plan.update(retention=retention,managed_recordings_may_be_deleted=retention=='oldest',
                    existing_recordings_untouched=retention!='oldest',
                    flat_and_native_recordings_preserved=True)
    if action=='native':plan['changes']=list(NATIVE_CHANGES)
    if clips is not None:plan['clips']=clips
    if not apply:return plan
    if clips is not None:require(current['clips_supported'],'Install firmware with selectable clip modes first. No setting changed.')
    require(current['supported'],'Install firmware with selectable recording support first. No setting changed.')
    if retention is not None:require(current['retention_supported'],'Install firmware with MP4 retention support first. No setting changed.')
    require(not current['temporary_trial'],'Finish the temporary audio trial before saving a recording format.')
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,'Native OTA state is pending or unrecognized.')
    # Only the master marker: a disabled profile's tuning marker and a capture marker have their own controls.
    held=ssh(target,'r=clear; for n in boot-pending; do p=/data/eufy-streaming/$n; '
             'if test -e "$p" || test -L "$p"; then '
             'if test -f "$p" && test "$(wc -c < "$p")" -le 64 && test "$(cat "$p")" = "$(cat /proc/sys/kernel/random/boot_id)"; then '
             'test $r = held || r=starting; else r=held; fi; fi; done; echo $r').strip()
    require(held!='starting','This boot is still confirming its start-up. Wait until status shows the start-up confirmed. No setting changed.')
    if held!='clear':
        # Recommend retry only where profile status says it will accept this state.
        import tuning
        try:profile=tuning.status(target,ssh)
        except Stop:profile=None
        require(not(profile and profile['retry_available']),FALLBACK_HELD+' No setting changed.')
        require(not(profile and profile['pending_diagnostic']),'An earlier boot that did not finish starting is holding the camera in its start-up fallback, '
                'and a diagnostic request is waiting for the next boot. Reboot once with reboot <camera> --apply; the camera uses the request up as it starts. '
                'Then run profile <camera>: if it still offers Retry, run profile <camera> retry --apply and reboot again. No setting changed.')
        require(not(profile is None or profile['supported']),'An earlier boot that did not finish starting is holding the camera in its start-up fallback, '
                'and retry cannot clear it yet. Run profile <camera> to see why. No setting changed.')
        raise Stop('An earlier boot that did not finish starting is holding the camera in its start-up fallback. '
                   'This firmware has no command that clears it, and an update refuses while it is there. '
                   'Open an issue with the output of status and recording. No setting changed.')
    if action=='plain':
        require(ssh(target,TIMING_NEEDED).strip()=='ok','This firmware starts MP4 recording only with retained RTSP timing. '
                'Run timing <camera> rtsp, then timing <camera> persist, first. No setting changed.')
    command="""set -eu
state=/data/eufy-streaming
test -d "$state" && test ! -L "$state"
test "$(cat /system/streaming-v1/recording-version)" = 1
for name in boot-pending trial capture-next-boot; do
 if test -e "$state/$name" || test -L "$state/$name"; then exit 1; fi
done
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
test ! -e /userdata/user_info/.eufy-motion-lock
test ! -L "$state/recording-mode"
test ! -L "$state/recording-boot-pending"
(cd /system/streaming-v1 && md5sum -c manifest.md5 >/dev/null)
umask 077
# A lock from an earlier boot was abandoned by a power cut: no command outlives a reboot.
# One with no boot ID (older installers, or mid-creation) still refuses.
# Both must be whole boot IDs: an empty or partial file is a lock still being taken.
now=$(cat /proc/sys/kernel/random/boot_id)
case "$now" in [0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) ;; *) exit 1;; esac
if test -d "/data/eufy-streaming/.recording-config-lock" && test ! -L "/data/eufy-streaming/.recording-config-lock" && test -f "/data/eufy-streaming/.recording-config-lock/boot" && test ! -L "/data/eufy-streaming/.recording-config-lock/boot" && test "$(wc -c < "/data/eufy-streaming/.recording-config-lock/boot")" -eq 37; then
 was=$(cat "/data/eufy-streaming/.recording-config-lock/boot")
 # Clear it under a brief second lock, checking again inside: two commands that both saw the
 # old lock must not both clear it, or one would clear the other's new lock.
 case "$was" in [0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) if test "$was" != "$now" && mkdir "/data/eufy-streaming/.recording-config-reclaim" 2>/dev/null; then
  if test "$(cat "/data/eufy-streaming/.recording-config-lock/boot" 2>/dev/null)" = "$was"; then rm "/data/eufy-streaming/.recording-config-lock/boot" && rmdir "/data/eufy-streaming/.recording-config-lock" || :; fi
  rmdir "/data/eufy-streaming/.recording-config-reclaim"
 fi;; esac
fi
mkdir "/data/eufy-streaming/.recording-config-lock"
file=
trap 'test -z "$file" || rm -f "$file"; rm -f "/data/eufy-streaming/.recording-config-lock/boot" "/data/eufy-streaming/.recording-config-lock/.boot"; rmdir "/data/eufy-streaming/.recording-config-lock"' EXIT
# Written aside and moved in, so the boot file is never seen part-written.
printf '%s\n' "$now" > "/data/eufy-streaming/.recording-config-lock/.boot"
mv "/data/eufy-streaming/.recording-config-lock/.boot" "/data/eufy-streaming/.recording-config-lock/boot"
test ! -L "$state/video-codec"
if test '@MODE@' = native && test -e "$state/video-codec"; then
 test "$(cat "$state/video-codec")" = h264
fi
file=$(mktemp "$state/.recording-mode.XXXXXX")
printf '%s\n' '@MODE@' > "$file"
sync
mv "$file" "$state/recording-mode"
# Explicit format selection also permits retry after a failed previous start.
rm -f "$state/recording-boot-pending"
sync
""".replace('@MODE@',action)
    if retention is not None:
        setting="""test "$(cat /system/streaming-v1/retention-version)" = 1
test ! -L "$state/recording-retention"
test ! -e "$state/recording-retention" || test -f "$state/recording-retention"
file=$(mktemp "$state/.recording-retention.XXXXXX")
printf '%s\\n' '@RETENTION@' > "$file"
sync
mv "$file" "$state/recording-retention"
""".replace('@RETENTION@',retention)
        command=command.replace('file=$(mktemp "$state/.recording-mode.XXXXXX")',setting+'file=$(mktemp "$state/.recording-mode.XXXXXX")')
    if clips is not None:
        setting="""test "$(cat /system/streaming-v1/recording-clips-version)" = 1
test ! -L "$state/recording-clips"
test ! -e "$state/recording-clips" || test -f "$state/recording-clips"
file=$(mktemp "$state/.recording-clips.XXXXXX")
printf '%s\\n' '@CLIPS@' > "$file"
sync
mv "$file" "$state/recording-clips"
""".replace('@CLIPS@',clips)
        command=command.replace('file=$(mktemp "$state/.recording-mode.XXXXXX")',setting+'file=$(mktemp "$state/.recording-mode.XXXXXX")')
    ssh(target,command)
    after=status(target,ssh)
    if clips is not None:require(after['clips_configured']==clips,'Clip mode readback differs; inspect before rebooting.')
    require(after['configured']==action,'Recording format readback differs; inspect before rebooting.')
    if retention is not None:require(after['retention_configured']==retention,'Retention readback differs; inspect before rebooting.')
    result={**plan,'camera_changes':True,'saved_verified':True,'running_process_untouched':True}
    # The format is saved, but a timing marker an earlier boot left keeps timing off until it is cleared.
    try:
        capture=ssh(target,'p=/data/eufy-streaming/capture-boot-pending; if test -e "$p" || test -L "$p"; then '
                    'if test -f "$p" && test "$(wc -c < "$p")" -le 64 && test "$(cat "$p")" = "$(cat /proc/sys/kernel/random/boot_id)"; then echo current; else echo previous; fi; '
                    'else echo none; fi').strip()
    except Stop:
        # The save is verified; only this advisory check failed.
        result['next_step']='Saved, but the check for a timing marker an earlier boot left did not finish. Run profile <camera> before rebooting.'
        return result
    if capture=='previous':
        import tuning
        try:profile=tuning.status(target,ssh)
        except Stop:profile=None
        result['startup_fallback_remains']='timing'
        # timing off discards the saved timing mode, so suggest it only on firmware without profile retry.
        if profile is None:step='Run profile <camera> to see how to clear it.'
        # A steady20 retry saves steady20; with the profile off that would change the owner's choice.
        elif profile['retry_kind']=='startup' or (profile['retry_available'] and profile['configured']=='steady20'):
            step='Clear it with profile <camera> retry --apply, then reboot.'
        elif profile['supported']:step='Retry cannot clear it yet; run profile <camera> to see why.'
        else:step=('Clear it with timing <camera> off --apply. To keep timing, run timing <camera> rtsp --apply, '
                   'reboot into the trial, check it, then run timing <camera> persist --apply.')
        result['next_step']='An earlier boot left its timing start-up marker, so timing stays off and recording may fall back. '+step
    return result

# The owned Home sender admits only a timed launch, so plain recording needs retained timing.
TIMING_NEEDED="""if test -e /system/streaming-v1/home-sender-owned.so && case "$(cat /data/eufy-streaming/capture-mode 2>/dev/null || :)" in rtsp|video) false;; *) true;; esac; then echo timing; else echo ok; fi"""

STOP_COMMAND="""set -eu
if test ! -e /system/streaming-v1/recording-version; then
 mode=$(cat /tmp/eufy-streaming/audio-stream-mode 2>/dev/null || echo off)
 case "$mode" in off|stream48) ;; *) exit 1;; esac
 printf '{"writer_released":true,"legacy":true}\\n'; exit 0
fi
test "$(cat /system/streaming-v1/recording-version)" = 1
set -f
found=
supervisor=
for pid in $(pidof recording-tool 2>/dev/null || true); do
 case "$pid" in ''|*[!0-9]*) exit 1;; esac
 test "$(readlink /proc/$pid/exe 2>/dev/null || true)" = /system/streaming-v1/recording-tool || continue
 args=$(tr '\\000' '\\n' < /proc/$pid/cmdline)
 set -- $args
 test "$#" = 7 || continue
 test "$1" = /system/streaming-v1/recording-tool || continue
 case "$2" in run|resume|supervise) ;; *) continue;; esac
 case "$3" in ''|*[!0-9]*) exit 1;; esac
 if test "$2" = supervise; then
  test -z "$supervisor"
  supervisor=/proc/$pid/fd/$3
 else
  test -z "$found"
  found=/proc/$pid/fd/$3
 fi
done
if test -n "$supervisor"; then found=$supervisor; fi
if test -z "$found"; then printf '{"writer_released":true,"absent":true}\\n'; exit 0; fi
exec /system/streaming-v1/recording-tool stop-map "$found"
"""

def stop_for_restart(target,ssh):
    # The helper pins and validates the mapping, then waits for the writer's
    # file lock to be released. No process signal or uncertain restart replay.
    raw=ssh(target,STOP_COMMAND,timeout=20)
    try:result=json.loads(raw,object_pairs_hook=unique_object)
    except (ValueError,TypeError):raise Stop('Recorder stop result is unreadable; restart not requested.') from None
    require(isinstance(result,dict) and result.get('writer_released') is True,
            'Recorder has not released storage; restart not requested.')
    absent=(result.get('absent') is True and 'drained' not in result and 'error' not in result and 'not_started' not in result)
    drained=(result.get('drained') is True and 'absent' not in result and 'not_started' not in result and
             ('error' not in result or type(result['error']) is int and result['error']==0))
    not_started=(result.get('not_started') is True and result.get('drained') is False and
                 'absent' not in result and type(result.get('error')) is int and result['error']==0)
    # An image without a managed recorder has nothing to drain.
    legacy=result.get('legacy') is True and not {'absent','drained','not_started','error'}&set(result)
    require(legacy or 'legacy' not in result and (absent or drained or not_started),
            'Recorder did not finish draining; restart not requested.')
    return result
