"""Next-boot video codec selection for the shared RTSP/plain-MP4 encoder."""
from common import require

STATUS = """set -eu
for entry in /data/eufy-streaming/video-codec /tmp/eufy-streaming/video-codec; do
 test ! -L "$entry"
 if test -e "$entry"; then test -f "$entry"; test "$(wc -c < "$entry")" -le 8; fi
done
printf 'version='; cat /system/streaming-v1/video-codec-version 2>/dev/null || echo absent
printf 'configured='; cat /data/eufy-streaming/video-codec 2>/dev/null || echo h264
printf 'boot_selected='; cat /tmp/eufy-streaming/video-codec 2>/dev/null || echo unknown
"""


def status(target, ssh):
    text = ssh(target, STATUS)
    require(isinstance(text, str) and len(text) < 512, 'Invalid video codec status.')
    rows = {}
    for line in text.splitlines():
        require('=' in line, 'Incomplete video codec status.')
        key, value = line.split('=', 1)
        require(key not in rows, 'Ambiguous video codec status.')
        rows[key] = value
    require(set(rows) == {'version', 'configured', 'boot_selected'}, 'Incomplete video codec status.')
    require(rows['configured'] in ('h264', 'h265') and rows['boot_selected'] in ('h264', 'h265', 'unknown'),
            'Unknown video codec setting; inspect before changing it.')
    return {'supported': rows['version'] == '1', 'configured': rows['configured'],
            'boot_selected': rows['boot_selected'], 'homekit_codec': 'h264',
            'shared_outputs': ['rtsp', 'plain-mp4'], 'playback_verified': False,
            'camera_changes': False}


def configure(target, action, ssh, apply=False):
    require(action in ('status', 'h264', 'h265'), 'Unknown video codec.')
    current = status(target, ssh)
    if action == 'status':
        return current
    plan = {'codec': action, 'camera_changes': False, 'effective': 'next normal reboot',
            'homekit_codec': 'h264', 'shared_outputs': ['rtsp', 'plain-mp4'],
            'requires_plain_recording': action == 'h265', 'supported': current['supported']}
    if not apply:
        return plan
    require(current['supported'], 'Install firmware with selectable video codecs first. No setting changed.')
    require(ssh(target, 'cat /userdata/user_info/ota_label') == '\0' * 4,
            'Native OTA state is pending or unrecognized.')
    command = """set -eu
state=/data/eufy-streaming
test -d "$state"
test ! -L "$state"
test "$(cat /system/streaming-v1/video-codec-version)" = 1
for name in boot-pending trial capture-next-boot; do
 if test -e "$state/$name" || test -L "$state/$name"; then exit 1; fi
done
# A plain start that failed on an earlier boot still allows the return to H.264.
if test -e "$state/recording-boot-pending" || test -L "$state/recording-boot-pending"; then
 test '@CODEC@' = h264 || exit 1
 test -f "$state/recording-boot-pending" && test ! -L "$state/recording-boot-pending" || exit 1
 test "$(cat "$state/recording-boot-pending")" != "$(cat /proc/sys/kernel/random/boot_id)" || exit 1
fi
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
test ! -e /userdata/user_info/.eufy-motion-lock
test ! -L "$state/video-codec"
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
if test '@CODEC@' = h265; then
 test ! -L "$state/recording-mode"
 test "$(cat "$state/recording-mode")" = plain
fi
file=$(mktemp "$state/.video-codec.XXXXXX")
printf '%s\n' '@CODEC@' > "$file"
sync
mv "$file" "$state/video-codec"
sync
""".replace('@CODEC@', action)
    ssh(target, command)
    after = status(target, ssh)
    require(after['configured'] == action, 'Video codec readback differs; inspect before rebooting.')
    return {**plan, 'camera_changes': True, 'saved_verified': True, 'running_process_untouched': True}
