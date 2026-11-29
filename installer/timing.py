"""Configure capture timestamps for future boots; never patch or reboot live code."""
import json
from common import Stop, require

MODES=('off','rtsp','video')
STATUS="""printf 'audio_capture_version='; cat /system/streaming-v1/audio-capture-version 2>/dev/null || echo absent
printf 'policy_version='; cat /system/streaming-v1/capture-policy-version 2>/dev/null || echo absent
printf 'configured='; if test -f /data/eufy-streaming/capture-mode; then cat /data/eufy-streaming/capture-mode; else echo off; fi
printf 'persistent_unconfirmed='; if test -e /data/eufy-streaming/capture-boot-pending || test -L /data/eufy-streaming/capture-boot-pending; then echo yes; else echo no; fi
printf 'audio_conflict='; if test -e /tmp/eufy-streaming/audio-stream-mode || { test -e /data/eufy-streaming/recording-mode && test "$(cat /data/eufy-streaming/recording-mode)" != native; }; then echo yes; else echo no; fi
printf 'version='; cat /system/streaming-v1/capture-version 2>/dev/null || echo absent
printf 'pending='; if test -f /data/eufy-streaming/capture-next-boot; then cat /data/eufy-streaming/capture-next-boot; else echo off; fi
printf 'running='; cat /tmp/eufy-streaming/capture-mode 2>/dev/null || echo off
printf 'boot_status='; cat /tmp/eufy-streaming/status 2>/dev/null || echo unknown
printf 'capture_status='; cat /tmp/eufy-streaming/capture-status 2>/dev/null || echo none
printf 'enabled='; if test -f /data/eufy-streaming/enabled && test ! -e /data/eufy-streaming/disabled; then echo yes; else echo no; fi
printf 'unconfirmed='; if test -e /data/eufy-streaming/boot-pending || test -e /data/eufy-streaming/trial; then echo yes; else echo no; fi
"""


def validate(action,apply):
    require(action in ('status','rtsp','video','cancel','persist','off'),'Unknown timing action.')
    require(not (action=='status' and apply),'Choose a timing setting with --apply.')


def status(target,ssh):
    values=dict(line.split('=',1) for line in ssh(target,STATUS).splitlines() if '=' in line)
    pending=values.get('pending');running=values.get('running')
    require(pending in MODES and running in MODES,'Unrecognized timing state; inspect before changing it.')
    configured=values.get('configured','off')
    require(configured in ('off','rtsp'),'Unrecognized persistent timing setting.')
    result={'combined_audio_timing_supported':values.get('audio_capture_version')=='1','audio_profile_conflict':values.get('audio_conflict','no')!='no','supported':values.get('version')=='2','pending_next_boot':pending,'running_mode':running,
            'runtime_verified':False,'correction_state':'off' if running=='off' else 'unknown',
            'boot_status':values.get('boot_status','unknown'),'last_attempt':values.get('capture_status','unknown'),
            'streaming_confirmed':values.get('enabled')=='yes' and values.get('unconfirmed')=='no' and values.get('boot_status')=='confirmed',
            'persistent_timing_available':values.get('policy_version')=='1',
            'configured_mode':configured,'persistent_boot_unconfirmed':values.get('persistent_unconfirmed','no')=='yes',
            'playback_verified':False}
    if running!='off':
        require(result['supported'],'A timing state exists without its matching firmware helpers.')
        text=ssh(target,"""name=streaming-launch
if test "$(cat /tmp/eufy-streaming/quality 2>/dev/null)" = balanced; then name=streaming-launch-balanced; fi
if test -e /tmp/eufy-streaming/frame-rate || test -L /tmp/eufy-streaming/frame-rate; then
 test -f /tmp/eufy-streaming/frame-rate && test ! -L /tmp/eufy-streaming/frame-rate && test "$(wc -c < /tmp/eufy-streaming/frame-rate)" -eq 3 || exit 1
 case "$(cat /tmp/eufy-streaming/frame-rate)" in 20) name="$name-fps20";; *) exit 1;; esac
fi
main=$(pidof home_security || :)
case "$main" in ''|*[!0-9]*) echo '{"hooks_verified":false,"latched_off":false,"epoch_state":4294967295}'; exit 0;; esac
/system/streaming-v1/$name inspect-capture "$main" @MODE@
code=$?; test "$code" = 0 -o "$code" = 4 -o "$code" = 5
""".replace('@MODE@',running))
        try:probe=json.loads(text)
        except (ValueError,TypeError):raise Stop('Timing inspection returned invalid data.') from None
        require(isinstance(probe,dict) and type(probe.get('hooks_verified')) is bool and
                type(probe.get('latched_off')) is bool and type(probe.get('epoch_state')) is int,
                'Timing inspection returned incomplete data.')
        epoch=probe['epoch_state'];verified=probe['hooks_verified'] and epoch in range(4) and probe['latched_off']==(epoch==3)
        result['runtime_verified']=verified and epoch!=3 and not probe['latched_off']
        result['correction_state']=({0:'waiting-for-frame',1:'initializing',2:'anchored',3:'latched-off'}.get(epoch,'unknown')
                                    if verified else 'unverified')
    return result


def persistent(target,action,ssh,before,apply):
    desired='rtsp' if action=='persist' else 'off'
    plan={'action':action,'configured_mode':desired,'camera_changes':False,
          'effective':'next normal boot; current process unchanged','reboot_requested':False}
    if not apply:return plan
    require(before['persistent_timing_available'],'Install firmware with persistent timing support first.')
    if action=='persist':
        require(before['streaming_confirmed'] and before['running_mode']=='rtsp' and
                before['runtime_verified'] and before['correction_state']=='anchored',
                'First complete a healthy RTSP timing trial before retaining it.')
        require(before['pending_next_boot']=='off','Cancel the pending timing trial before retaining this mode.')
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,'Native OTA is pending or unrecognized.')
    command='''set -eu
state=/data/eufy-streaming
test -d "$state" && test ! -L "$state"
test "$(cat /system/streaming-v1/capture-policy-version)" = 1
for name in capture-mode capture-boot-pending capture-next-boot; do
 test ! -L "$state/$name"
 test ! -e "$state/$name" || test -f "$state/$name"
done
'''
    if action=='persist':
        command+='''test "$(cat /tmp/eufy-streaming/status)" = confirmed
test "$(cat /tmp/eufy-streaming/capture-mode)" = rtsp
test ! -e "$state/boot-pending" && test ! -e "$state/trial" && test ! -e "$state/recording-boot-pending"
test ! -e "$state/capture-next-boot"
(cd /system/streaming-v1 && md5sum -c manifest.md5 >/dev/null)
'''
    command+='''umask 077
file=$(mktemp "$state/.capture-setting.XXXXXX")
trap 'rm -f "$file"' EXIT
printf '%s\\n' '@MODE@' > "$file"
sync
mv "$file" "$state/capture-mode"
rm -f "$state/capture-boot-pending" "$state/capture-next-boot"
sync
'''.replace('@MODE@',desired)
    ssh(target,command)
    after=status(target,ssh)
    require(after['configured_mode']==desired and not after['persistent_boot_unconfirmed'] and after['pending_next_boot']=='off',
            'Persistent timing readback differs; inspect before rebooting.')
    return {**plan,'camera_changes':True,'saved_verified':True}


def configure(target,action,ssh,apply=False):
    validate(action,apply)
    before=status(target,ssh)
    if action=='status':return before
    if action in ('persist','off'):return persistent(target,action,ssh,before,apply)
    desired='off' if action=='cancel' else action
    plan={'action':action,'pending_next_boot':desired,'camera_changes':False,
          'effective':'next boot only' if action!='cancel' else 'pending trial cancelled; current boot unchanged',
          'reboot_requested':False,'running_process_untouched':True,'persistent_timing_available':before['persistent_timing_available'],
          'installed_hook_available':before['supported']}
    if not apply:return plan
    if action!='cancel':
        require(not before['audio_profile_conflict'] or before['combined_audio_timing_supported'],'Timing trials are not yet integrated with high-rate audio/plain-MP4 recording. No setting changed.')
        require(before['supported'],'Install the candidate with timing trial support first. No setting changed.')
        require(before['streaming_confirmed'],'Confirm the streaming profile and a healthy normal boot before a timing trial.')
        require(before['running_mode']=='off' or before['runtime_verified'],'The active timing trial is unverified; inspect it before arming another.')
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,'Native OTA state is pending or unrecognized.')
    command="""set -eu
state=/data/eufy-streaming
test -d "$state" && test ! -L "$state"
test ! -L "$state/capture-next-boot"
test ! -e "$state/capture-next-boot" || test -f "$state/capture-next-boot"
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
"""
    if action=='cancel':command+='rm -f "$state/capture-next-boot"\nsync\n'
    else:
        command+="""test -f "$state/enabled" && test ! -e "$state/disabled"
test ! -e "$state/boot-pending" && test ! -e "$state/trial"
if test "$(cat /system/streaming-v1/audio-capture-version 2>/dev/null || :)" != 1; then
 test ! -e /tmp/eufy-streaming/audio-stream-mode
test ! -L "$state/recording-mode"
if test -e "$state/recording-mode"; then test "$(cat "$state/recording-mode")" = native; fi
fi
test "$(cat /tmp/eufy-streaming/status)" = confirmed
test "$(cat /system/streaming-v1/capture-version)" = 2
(cd /system/streaming-v1 && md5sum -c manifest.md5 >/dev/null)
umask 077
file=$(mktemp "$state/.capture.XXXXXX")
trap 'rm -f "$file"' EXIT
printf '%s\n' '@MODE@' > "$file"
sync
mv "$file" "$state/capture-next-boot"
sync
""".replace('@MODE@',action)
    ssh(target,command)
    after=status(target,ssh)
    require(after['pending_next_boot']==desired,'Timing request readback differs; inspect status before rebooting.')
    return {**plan,'camera_changes':True,'saved_verified':True}
