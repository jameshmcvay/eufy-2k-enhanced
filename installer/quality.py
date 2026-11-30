"""Select a bundled video profile for the next normal boot; no live patching."""
import json
from common import Stop, require
from resolution import size

PROFILES = {'balanced':[1920,1080,25,2000], 'detail':[2304,1296,25,1999]}
STATE='/data/eufy-streaming'


def rtsp_encoder(value, fps):
    """RTSP/SD encoder [width, height, fps, kbps] for a saved resolution value, or None if unreadable."""
    try:width,height,kbps=size(value)
    except Stop:return None
    return [width,height,fps,kbps]


def status(target, ssh):
    text=ssh(target,"""set -eu
printf 'version='; cat /system/streaming-v1/quality-version 2>/dev/null || echo absent
printf 'configured='; cat /data/eufy-streaming/quality 2>/dev/null || echo default
printf 'running='; cat /tmp/eufy-streaming/quality 2>/dev/null || echo legacy
printf 'rtsp='; if test -e /data/eufy-streaming/rtsp-resolution; then dd if=/data/eufy-streaming/rtsp-resolution bs=16 count=1 2>/dev/null | sed -n 1p; else echo 1080p; fi
printf 'rtsp_running='; if test -e /tmp/eufy-streaming/rtsp-resolution; then dd if=/tmp/eufy-streaming/rtsp-resolution bs=16 count=1 2>/dev/null | sed -n 1p; else echo 1080p; fi
printf 'tuning_version=';
if test -e /system/streaming-v1/tuning-profile-version || test -L /system/streaming-v1/tuning-profile-version; then
 test -f /system/streaming-v1/tuning-profile-version && test ! -L /system/streaming-v1/tuning-profile-version && test "$(wc -c < /system/streaming-v1/tuning-profile-version)" -eq 2 || exit 1
 cat /system/streaming-v1/tuning-profile-version
else echo absent; fi
printf 'frame_rate=';
if test -e /tmp/eufy-streaming/frame-rate || test -L /tmp/eufy-streaming/frame-rate; then
 test -f /tmp/eufy-streaming/frame-rate && test ! -L /tmp/eufy-streaming/frame-rate && test "$(wc -c < /tmp/eufy-streaming/frame-rate)" -le 3 || exit 1
 cat /tmp/eufy-streaming/frame-rate
else echo 25; fi
""")
    values=dict(line.split('=',1) for line in text.splitlines() if '=' in line)
    supported=values.get('version')=='1'
    configured=values.get('configured')
    if configured=='default':configured='balanced' if supported else 'detail'
    require(configured in PROFILES,'Unknown saved video quality; inspect before changing it.')
    rate=values.get('frame_rate','25')
    require(rate in ('20','25'),'Unknown running frame-rate selection; inspect before changing profiles.')
    running=values.get('running','unknown')
    running_home=list(PROFILES[running]) if running in PROFILES else None
    if running_home:running_home[2]=int(rate)
    tuning=None
    next_rate=25
    require(values.get('tuning_version','absent') in ('absent','1'),'Unknown persistent profile capability.')
    if values.get('tuning_version')=='1':
        from tuning import status as tuning_status
        tuning=tuning_status(target,ssh)
        next_rate=tuning['next_boot_frame_rate']
    saved_home=list(PROFILES[configured]);saved_home[2]=next_rate
    return {'supported':supported,'configured':configured,'running':values.get('running','unknown'),
            # Any saved file counts as 2K here: an unreadable one must not unlock 1296p HomeKit.
            'rtsp_resolution':'1080p' if values.get('rtsp','1080p')=='1080p' else '2k',
            'homekit_encoder':saved_home,'rtsp_sd_encoder':rtsp_encoder(values.get('rtsp','1080p'),next_rate),
            'profiles':PROFILES,'playback_verified':False,
            'running_frame_rate':int(rate),'next_boot_frame_rate':next_rate,
            'temporary_frame_rate':rate!='25' and next_rate!=int(rate),'streaming_profile':tuning,
            'running_homekit_encoder':running_home,
            'running_rtsp_sd_encoder':rtsp_encoder(values.get('rtsp_running','1080p'),int(rate)) if running_home else None,
            'running_scope':'Boot-selected profile targets, not measured hardware output or frame pacing.'}


def configure(target, action, ssh, apply=False, camera='CAMERA'):
    require(action in ('status',*PROFILES),'Unknown video profile.')
    current=status(target,ssh)
    if action=='status':return current
    plan={'action':action,'camera_changes':False,'effective':'next normal reboot','rtsp_resolution':current['rtsp_resolution'],
          'homekit_encoder':[PROFILES[action][0],PROFILES[action][1],current['next_boot_frame_rate'],PROFILES[action][3]],'rtsp_sd_encoder':current['rtsp_sd_encoder']}
    require(action!='detail' or current['rtsp_resolution']!='2k',
            'RTSP and SD are saved at 2K, which fits in video memory only with HomeKit at 1080p. '
            f'Run ./eufyctl resolution {camera} 1080p --apply first; nothing was changed.')
    if not apply:return plan
    require(current['supported'],'The installed firmware does not contain selectable profiles. No setting changed.')
    # Never clear a trial/failed-boot marker or interrupt pending native OTA.
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,'Native OTA state is pending or unrecognized.')
    command="""set -eu
state=/data/eufy-streaming
test -d "$state" && test ! -L "$state"
test ! -e "$state/boot-pending" && test ! -e "$state/trial"
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
test ! -L "$state/quality"
test "$(cat /system/streaming-v1/quality-version)" = 1
(cd /system/streaming-v1 && md5sum -c manifest.md5 >/dev/null)
umask 077
file=$(mktemp "$state/.quality.XXXXXX")
trap 'rm -f "$file"' EXIT
printf '%s\n' '@QUALITY@' > "$file"
sync
mv "$file" "$state/quality"
sync
""".replace('@QUALITY@',action)
    ssh(target,command)
    result=status(target,ssh)
    require(result['configured']==action,'Video quality readback differs; inspect before rebooting.')
    return {**plan,'camera_changes':True,'saved_verified':True,'running_process_untouched':True}
