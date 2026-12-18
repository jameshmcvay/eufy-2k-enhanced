"""Select a coherent persistent streaming bundle without touching live processes."""
from common import require

ACTIONS=('status','steady20','off','retry')
STATUS=r'''set -eu
state=/data/eufy-streaming
runtime=/tmp/eufy-tuning
stream=/tmp/eufy-streaming
package=/system/streaming-v1
for directory in "$state" "$runtime" "$stream" "$package"; do test ! -L "$directory"; done
read_value() {
 if test -e "$2" || test -L "$2"; then
  test -f "$2" && test ! -L "$2" || return 1
  test "$(wc -c < "$2")" -le 64 || return 1
  value=$(cat "$2")
  test "$(wc -c < "$2")" -eq "$((${#value}+1))" || return 1
 else value=$3; fi
 printf '%s=%s\n' "$1" "$value"
}
read_value version "$package/tuning-profile-version" absent
read_value configured "$state/tuning-profile" off
read_value selection "$runtime/selection" absent
read_value selection_status "$runtime/status" absent
read_value driver /tmp/eufy-audio-driver/status absent
read_value recording "$state/recording-mode" native
read_value codec "$state/video-codec" h264
read_value timing "$state/capture-mode" off
read_value startup "$stream/status" absent
read_value boot_id /proc/sys/kernel/random/boot_id absent
read_value failed_boot "$state/boot-pending" absent
failed=$value
read_value capture_failed_boot "$state/capture-boot-pending" absent
if printf '%s\n' "$failed" | grep -Eq '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$'; then
 test ! -L "$state/recovery-$failed"
 read_value archived_capture "$state/recovery-$failed/capture-boot-pending" absent
else printf 'archived_capture=absent\n'; fi
# Named after the marker a start-up retry removes last, so it outlasts a reboot.
key=
for name in boot-pending tuning-boot-pending recording-boot-pending capture-boot-pending; do
 if test -f "$state/$name" && test ! -L "$state/$name" && test "$(wc -c < "$state/$name")" -le 64; then key=$(cat "$state/$name"); break; fi
done
# One boot ID and its newline, with only commands the camera's busybox has (no head):
# 37 bytes, a lower-case UUID, and byte for byte that UUID and a newline (no NUL).
boot_marker() {
 test -f "$1" && test ! -L "$1" && test "$(wc -c < "$1")" -eq 37 || return 1
 v=$(cat "$1")
 case "$v" in [0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) test "$(printf '%s\n' "$v" | md5sum)" = "$(md5sum < "$1")"; return;; esac
 return 1
}
printf 'markers_valid='; valid=yes
for name in boot-pending tuning-boot-pending recording-boot-pending capture-boot-pending; do
 if test -e "$state/$name" || test -L "$state/$name"; then boot_marker "$state/$name" || valid=no; fi
done
echo "$valid"
printf 'startup_archive='
case "$key" in ''|*[!a-z0-9-]*) echo no;; *) if test -d "$state/recovery-startup-$key" && test ! -L "$state/recovery-startup-$key"; then echo yes; else echo no; fi;; esac
# Retry finishes claims only in the archive a live marker names, and only in one archive.
printf 'startup_claim='; claim=no; dir=
for path in "$state"/recovery-startup-*/.claim-*; do
 test -e "$path" || test -L "$path" || continue
 test -z "$dir" || test "$dir" = "${path%/.claim-*}" || claim=conflict
 dir=${path%/.claim-*}; test "$claim" = conflict || claim=yes
 # Only a claim retry can settle: a marker name, its archived copy, an earlier boot's archive.
 name=${path##*/.claim-}
 case "$name" in boot-pending|tuning-boot-pending|recording-boot-pending|capture-boot-pending) ;; *) claim=conflict;; esac
 test -f "$path" && test ! -L "$path" && test -f "$dir/$name" && test ! -L "$dir/$name" && test ! -L "$dir" || claim=conflict
 test "${dir##*/recovery-startup-}" != "$(cat /proc/sys/kernel/random/boot_id)" || claim=conflict
 case "${dir##*/recovery-startup-}" in [0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) ;; *) claim=conflict;; esac
 # A marker recreated after the claim: retry refuses both together.
 test ! -e "$state/$name" && test ! -L "$state/$name" || claim=conflict
done
if test "$claim" = yes && test -n "$key" && test "$dir" != "$state/recovery-startup-$key"; then claim=conflict; fi
echo "$claim"
printf 'trial='; if test -e "$state/trial" || test -L "$state/trial"; then echo yes; else echo no; fi
printf 'enabled='; if test -f "$state/enabled" && test ! -L "$state/enabled" && test ! -e "$state/disabled" && test ! -L "$state/disabled"; then echo yes; else echo no; fi
printf 'other_pending='; if test -e "$state/boot-pending" || test -L "$state/boot-pending" || test -e "$state/trial" || test -L "$state/trial"; then echo yes; else echo no; fi
printf 'requests='; requests=no
for path in "$state/capture-next-boot" "$state/audio-driver-next-boot"; do if test -e "$path" || test -L "$path"; then requests=yes; fi; done
echo "$requests"
for name in tuning recording capture; do
 path="$state/$name-boot-pending"
 printf '%s_pending=' "$name"
 if test -e "$path" || test -L "$path"; then
  test -f "$path" && test ! -L "$path" && test "$(wc -c < "$path")" -le 64 || exit 1
  if test "$(cat "$path")" = "$(cat /proc/sys/kernel/random/boot_id)"; then echo current; else echo previous; fi
 else echo none; fi
done
printf 'related_pending='; related=yes
for name in recording capture; do
 path="$state/$name-boot-pending"
 if test -e "$path"; then
  if test ! -f "$state/tuning-boot-pending" || test "$(cat "$path")" != "$(cat "$state/tuning-boot-pending")"; then related=no; fi
 fi
done
echo "$related"
'''
KEYS={'version','configured','selection','selection_status','driver','recording','codec','timing',
      'enabled','other_pending','requests','tuning_pending','recording_pending','capture_pending','related_pending',
      'startup','boot_id','failed_boot','capture_failed_boot','archived_capture','trial','startup_archive','markers_valid','startup_claim'}


def validate(action, apply):
    require(action in ACTIONS,'Unknown streaming profile.')
    require(not(action=='status' and apply),'Choose a profile to save with --apply.')


def status(target, ssh):
    text=ssh(target,STATUS)
    require(isinstance(text,str) and len(text)<2048,'Invalid streaming profile status.')
    rows={}
    for line in text.splitlines():
        require('=' in line,'Incomplete streaming profile status.')
        key,value=line.split('=',1)
        require(key not in rows,'Ambiguous streaming profile status.')
        rows[key]=value
    require(set(rows)==KEYS,'Incomplete streaming profile status.')
    choices={'version':('absent','1'),'configured':('off','steady20-v1'),
             'selection':('absent','native','steady20-v1','fallback'),
             'recording':('native','plain'),'codec':('h264','h265'),'timing':('off','rtsp','video')}
    for key,values in choices.items():require(rows[key] in values,'Unrecognized streaming profile state: '+key)
    for key in ('enabled','other_pending','requests','related_pending','trial','startup_archive','markers_valid'):
        require(rows[key] in ('yes','no'),'Invalid streaming profile flag.')
    require(rows['startup_claim'] in ('yes','no','conflict'),'Invalid streaming profile flag.')
    for key in ('tuning_pending','recording_pending','capture_pending'):
        require(rows[key] in ('none','current','previous'),'Invalid streaming startup state.')
    import re
    for key in ('selection_status','driver','startup','boot_id','failed_boot','capture_failed_boot','archived_capture'):
        require(re.fullmatch(r'[a-z0-9-]{1,64}',rows[key]) is not None,'Invalid streaming startup receipt.')
    supported=rows['version']=='1'
    configured='steady20' if rows['configured']=='steady20-v1' else 'off'
    compatible=rows['recording']=='plain' and rows['codec']=='h265' and rows['timing'] in ('rtsp','video') and rows['enabled']=='yes'
    # A marker a retry moved aside but a power cut kept it from checking still counts until it is settled.
    claim=rows['startup_claim']!='no'
    # The firmware sees only live markers, so a claim blocks changes but does not predict a fallback.
    fallback=any(rows[key]!='none' for key in ('tuning_pending','recording_pending','capture_pending')) or rows['other_pending']=='yes'
    pending=fallback or claim
    active=rows['selection']=='steady20-v1' and rows['driver']=='empty-v1'
    next_rate=20 if supported and configured=='steady20' and compatible and not fallback else 25
    reason='steady20' if next_rate==20 else 'standard-profile'
    # Startup fallback and diagnostics do not promise the normal profile's rate.
    if fallback:next_rate=None;reason='startup-fallback'
    elif rows['enabled']=='no':next_rate=None;reason='streaming-disabled'
    elif rows['requests']=='yes':next_rate=None;reason='diagnostic-override'
    # Every retry kind needs each marker to be a whole boot ID.
    retry_ready=(supported and compatible and rows['markers_valid']=='yes' and rows['selection'] in ('fallback','native','absent')
                 and rows['tuning_pending']=='previous' and rows['related_pending']=='yes'
                 and rows['other_pending']=='no' and rows['requests']=='no')
    uuid=r'[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}'
    legacy_retry=(supported and rows['markers_valid']=='yes' and rows['recording']=='native' and rows['codec']=='h264'
                  and rows['timing'] in ('rtsp','video') and rows['enabled']=='yes' and rows['trial']=='no'
                  and rows['requests']=='no' and rows['tuning_pending']=='none' and rows['recording_pending']=='none'
                  and ((rows['capture_pending']=='previous' and rows['failed_boot']==rows['capture_failed_boot'])
                       or (rows['capture_pending']=='none' and rows['failed_boot']==rows['archived_capture']))
                  and re.fullmatch(uuid,rows['failed_boot']) is not None and re.fullmatch(uuid,rows['boot_id']) is not None
                  and rows['failed_boot']!=rows['boot_id']
                  and ((rows['startup']=='previous-unconfirmed-boot' and rows['selection'] in ('native','absent'))
                       or (rows['startup']=='persistent-tuning-fallback' and rows['selection']=='fallback'
                           and rows['selection_status']=='previous-unconfirmed-boot')))
    # Any other fallback left by an earlier boot, whatever the saved settings.
    markers=[rows[key] for key in ('tuning_pending','recording_pending','capture_pending')]
    master=rows['failed_boot']
    stale=(supported and rows['enabled']=='yes' and rows['markers_valid']=='yes' and rows['startup_claim']!='conflict'
           and rows['trial']=='no' and rows['requests']=='no' and re.fullmatch(uuid,rows['boot_id']) is not None
           and 'current' not in markers and master!=rows['boot_id']
           and ('previous' in markers or master!='absent' or claim))
    # A start-up retry this boot already began finishes as one; it never turns into a profile save.
    if stale and (rows['startup_archive']=='yes' or claim):retry_ready=legacy_retry=False
    # Claims in an archive retry would not use block every retry kind until someone looks.
    if rows['startup_claim']=='conflict':retry_ready=legacy_retry=False
    startup_retry=stale and not retry_ready and not legacy_retry
    kind='steady20' if retry_ready else 'legacy' if legacy_retry else 'startup' if startup_retry else None
    return {'supported':supported,'configured':configured,'boot_selected':rows['selection'],
            'boot_status':rows['selection_status'],'running_bundle': 'steady20' if active else 'off',
            'compatible_settings':compatible,'pending_diagnostic':rows['requests']=='yes',
            'unconfirmed_boot':'previous' if legacy_retry or startup_retry else rows['tuning_pending'],'other_startup_pending':pending,
            'retry_available':kind is not None,'retry_kind':kind,
            'boot_id':rows['boot_id'],'failed_boot':rows['failed_boot'],
            'next_boot_frame_rate':next_rate,'next_boot_reason':reason,
            'camera_changes':False,'playback_verified':False,'hardware_verified':False,
            'scope':'Saved and boot-selected configuration; not a playback or hardware-rate measurement.'}


GUARD=r'''set -eu
state=/data/eufy-streaming
package=/system/streaming-v1
runtime=/tmp/eufy-tuning
test -d "$state" && test ! -L "$state" || exit 1
test ! -L "$runtime"
awk '$2 == "/data" && $3 == "jffs2" && $4 ~ /(^|,)rw(,|$)/ {ok=1} END {exit !ok}' /proc/mounts
for path in /userdata/user_info/.eufy-rtsp-config-lock /userdata/user_info/.eufy-motion-lock; do
 test ! -e "$path" && test ! -L "$path" || exit 1
done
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
exact() { test -f "$1" && test ! -L "$1" && test "$(wc -c < "$1")" -eq "$((${#2}+1))" && test "$(cat "$1")" = "$2"; }
exact "$package/tuning-profile-version" 1
exact "$package/capture-priority-version" 1
(cd "$package" && md5sum -c manifest.md5 >/dev/null)
test "$(wc -c < /userdata/user_info/ota_label)" -eq 4
test "$(md5sum /userdata/user_info/ota_label | awk '{print $1}')" = f1d3ff8443297732862df21dc4e57262
for name in tuning-profile tuning-boot-pending recording-boot-pending capture-boot-pending; do
 test ! -L "$state/$name"
 test ! -e "$state/$name" || test -f "$state/$name"
done
'''
COMPATIBLE=r'''
exact "$state/recording-mode" plain
exact "$state/video-codec" h265
exact "$state/capture-mode" rtsp || exact "$state/capture-mode" video
test -f "$state/enabled" && test ! -L "$state/enabled" || exit 1
for name in disabled trial boot-pending; do test ! -e "$state/$name" && test ! -L "$state/$name" || exit 1; done
for path in "$state/capture-next-boot" "$state/audio-driver-next-boot"; do test ! -e "$path" && test ! -L "$path" || exit 1; done
'''


def retry_legacy(target,ssh,before,apply):
    """Retry only the identified legacy fallback; preserve settings and evidence."""
    plan={'action':'retry','profile':before['configured'],'retry_kind':'legacy',
          'camera_changes':False,'effective':'next normal reboot','reboot_requested':False,
          'running_process_untouched':True,'settings_preserved':True}
    if not apply:return plan
    import re,shlex
    uuid=r'[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}'
    boot=before['boot_id'];failed=before['failed_boot']
    require(re.fullmatch(uuid,boot) and re.fullmatch(uuid,failed) and boot!=failed,'Invalid failed boot identity.')
    command=GUARD+'''\nstream=/tmp/eufy-streaming
test ! -L "$stream"
exact /proc/sys/kernel/random/boot_id @BOOT@
exact "$state/boot-pending" @FAILED@
exact "$state/recording-mode" native
exact "$state/video-codec" h264
exact "$state/capture-mode" rtsp || exact "$state/capture-mode" video
test -f "$state/enabled" && test ! -L "$state/enabled" || exit 1
for name in disabled trial tuning-boot-pending recording-boot-pending; do
 test ! -e "$state/$name" && test ! -L "$state/$name" || exit 1
done
for path in "$state/capture-next-boot" "$state/audio-driver-next-boot"; do test ! -e "$path" && test ! -L "$path" || exit 1; done
if exact "$stream/status" persistent-tuning-fallback; then
 exact "$runtime/selection" fallback
 exact "$runtime/status" previous-unconfirmed-boot
else
 exact "$stream/status" previous-unconfirmed-boot
 if test -e "$runtime" || test -L "$runtime"; then
  test -d "$runtime" && test ! -L "$runtime" || exit 1
  exact "$runtime/selection" native
 fi
fi
'''.replace('@BOOT@',shlex.quote(boot)).replace('@FAILED@',shlex.quote(failed))
    if before['configured']=='steady20':command+='exact "$state/tuning-profile" steady20-v1\n'
    else:command+='test ! -e "$state/tuning-profile" && test ! -L "$state/tuning-profile" || exit 1\n'
    command+='archive="$state/recovery-'+failed+'"\n'+'''test ! -L "$archive"
if test -e "$archive"; then test -d "$archive"; else mkdir "$archive"; fi
# Refuse unexpected archive content; do not reuse another operation's folder.
for path in "$archive"/* "$archive"/.[!.]* "$archive"/..?*; do
 if test -e "$path" || test -L "$path"; then
  case "$path" in "$archive/boot-pending"|"$archive/capture-boot-pending") ;; *) exit 1;; esac
 fi
done
for name in boot-pending capture-boot-pending; do
 test ! -L "$state/$name" && test ! -L "$archive/$name" || exit 1
 if test -e "$archive/$name"; then exact "$archive/$name" @FAILED@; fi
 if test -e "$state/$name"; then
  exact "$state/$name" @FAILED@
  if test ! -e "$archive/$name"; then
   file=$(mktemp "$archive/.marker.XXXXXX")
   printf '%s\\n' @FAILED@ > "$file"
   mv "$file" "$archive/$name"
   file=
  fi
 fi
 exact "$archive/$name" @FAILED@
done
sync
# The master boot marker remains until its associated capture marker is gone.
# Interruption here retains fallback; the archived receipt permits resuming.
rm -f "$state/capture-boot-pending"
sync
rm "$state/boot-pending"
sync
'''.replace('@FAILED@',shlex.quote(failed))
    ssh(target,command)
    after=status(target,ssh)
    require(after['boot_id']==boot and after['configured']==before['configured']
            and not after['other_startup_pending'] and not after['pending_diagnostic'],
            'Retry readback differs; inspect status before rebooting.')
    return {**plan,'camera_changes':True,'saved_verified':True,'failure_evidence_retained':True,
            'next_boot_frame_rate':after['next_boot_frame_rate']}


MARKERS=('capture-boot-pending','recording-boot-pending','tuning-boot-pending','boot-pending')


def retry_startup(target,ssh,before,apply):
    """Clear every start-up marker an earlier boot left; archive them and keep all settings."""
    plan={'action':'retry','profile':before['configured'],'retry_kind':'startup',
          'camera_changes':False,'effective':'next normal reboot','reboot_requested':False,
          'running_process_untouched':True,'settings_preserved':True}
    if not apply:return plan
    import re,shlex
    boot=before['boot_id']
    require(re.fullmatch(r'[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}',boot),'Invalid boot identity.')
    command=GUARD+'''exact /proc/sys/kernel/random/boot_id @BOOT@
test -f "$state/enabled" && test ! -L "$state/enabled" || exit 1
for name in disabled trial capture-next-boot audio-driver-next-boot; do
 test ! -e "$state/$name" && test ! -L "$state/$name" || exit 1
done
key=
for name in boot-pending tuning-boot-pending recording-boot-pending capture-boot-pending; do
 if test -f "$state/$name" && test ! -L "$state/$name" && test "$(wc -c < "$state/$name")" -le 64; then key=$(cat "$state/$name"); break; fi
done
# With no marker left, a claim a power cut interrupted names the archive.
if test -z "$key"; then
 for path in "$state"/recovery-startup-*/.claim-*; do
  test -e "$path" || test -L "$path" || continue
  dir=${path%/.claim-*}; name=${dir##*/recovery-startup-}
  test -z "$key" || test "$key" = "$name" || exit 1
  case "$name" in [0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) ;; *) exit 1;; esac
  key=$name
 done
fi
case "$key" in ''|*[!a-z0-9-]*) exit 1;; esac
test "$key" != @BOOT@
archive="$state/recovery-startup-$key"
for path in "$state"/recovery-startup-*/.claim-*; do
 test -e "$path" || test -L "$path" || continue
 test "${path%/.claim-*}" = "$archive" || exit 1
done
test ! -L "$archive"
if test -e "$archive"; then test -d "$archive"; else mkdir "$archive"; fi
# Byte for byte: command substitution would drop trailing newlines.
same() { test "$(md5sum < "$1")" = "$(md5sum < "$2")" && test "$(wc -c < "$1")" -eq "$(wc -c < "$2")"; }
# One boot ID and its newline, with only commands the camera's busybox has (no head):
# 37 bytes, a lower-case UUID, and byte for byte that UUID and a newline (no NUL).
boot_marker() {
 test -f "$1" && test ! -L "$1" && test "$(wc -c < "$1")" -eq 37 || return 1
 v=$(cat "$1")
 case "$v" in [0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f]-[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) test "$(printf '%s\\n' "$v" | md5sum)" = "$(md5sum < "$1")"; return;; esac
 return 1
}
# A claimed marker is removed only if it matches its archived copy; otherwise it goes back.
settle() {
 claim="$archive/.claim-$1"
 if boot_marker "$claim" && same "$archive/$1" "$claim" && test "$(cat "$claim")" != @BOOT@; then rm "$claim"; sync; return 0; fi
 test ! -e "$state/$1" && test ! -L "$state/$1" && mv "$claim" "$state/$1"
 sync
 exit 1
}
found=
# Refuse unexpected archive content; do not reuse another operation's folder.
for path in "$archive"/* "$archive"/.[!.]* "$archive"/..?*; do
 if test -e "$path" || test -L "$path"; then
  case "${path##*/}" in @NAMES@|boot-failed) ;; .marker.??????) test -f "$path" && test ! -L "$path" && rm "$path" || exit 1;;
   .claim-*) # A claim a power cut interrupted.
    name=${path##*/.claim-}
    case "$name" in @NAMES@) ;; *) exit 1;; esac
    test -f "$path" && test ! -L "$path" && test -f "$archive/$name" && test ! -L "$archive/$name" || exit 1
    test ! -e "$state/$name" && test ! -L "$state/$name" || exit 1
    settle "$name"; found=1;;
   *) exit 1;; esac
 fi
done
keep() {
 test ! -L "$state/$1" && test ! -L "$archive/$1" || exit 1
 test -f "$state/$1" && test "$(wc -c < "$state/$1")" -le "$2" || exit 1
 if test -e "$archive/$1"; then test -f "$archive/$1" && same "$archive/$1" "$state/$1" || exit 1; return 0; fi
 file=$(mktemp "$archive/.marker.XXXXXX")
 cat "$state/$1" > "$file"
 mv "$file" "$archive/$1"
 file=
}
for name in @MARKERS@; do
 test ! -L "$state/$name" || exit 1
 test -e "$state/$name" || continue
 boot_marker "$state/$name" || exit 1
 value=$(cat "$state/$name")
 test "$value" != @BOOT@ || exit 1
 keep "$name" 64
 found=1
done
test -n "$found"
if test -e "$state/boot-failed" || test -L "$state/boot-failed"; then keep boot-failed 512; fi
sync
# Dependent markers first; the master marker last, as at boot. Remove only a
# marker whose archived copy still matches: one written since the scan stays.
for name in @MARKERS@; do
 test -e "$state/$name" || test -L "$state/$name" || continue
 test ! -L "$state/$name" && test -f "$archive/$name" && test ! -L "$archive/$name" || exit 1
 if test "$name" = boot-pending; then
  # A component marker written since its turn belongs to the current boot: keep the master.
  for d in capture-boot-pending recording-boot-pending tuning-boot-pending; do
   test ! -e "$state/$d" && test ! -L "$state/$d" || exit 1
  done
 fi
 mv "$state/$name" "$archive/.claim-$name"
 settle "$name"
done
'''.replace('@BOOT@',shlex.quote(boot)).replace('@MARKERS@',' '.join(MARKERS)).replace('@NAMES@','|'.join(MARKERS))
    ssh(target,command)
    after=status(target,ssh)
    require(after['boot_id']==boot and after['configured']==before['configured'] and after['retry_kind'] is None
            and after['unconfirmed_boot']=='none' and not after['other_startup_pending'] and not after['pending_diagnostic'],
            'Retry readback differs; inspect status before rebooting.')
    return {**plan,'camera_changes':True,'saved_verified':True,'failure_evidence_retained':True,
            'next_boot_frame_rate':after['next_boot_frame_rate']}


def configure(target, action, ssh, apply=False):
    validate(action,apply)
    before=status(target,ssh)
    if action=='status':return before
    if action=='retry' and before['retry_kind']=='legacy':return retry_legacy(target,ssh,before,apply)
    if action=='retry' and before['retry_kind']=='startup':return retry_startup(target,ssh,before,apply)
    desired='off' if action=='off' else 'steady20'
    plan={'action':action,'profile':desired,'camera_changes':False,
          'effective':'next normal reboot','reboot_requested':False,'running_process_untouched':True}
    if not apply:return plan
    require(before['supported'],'Install firmware with persistent streaming profiles first.')
    if action!='off':
        require(before['compatible_settings'],'Steady20 requires plain MP4 recording, HEVC and saved RTSP timing. Configure those settings first.')
        require(not before['pending_diagnostic'],'Finish or cancel the pending diagnostic before saving a persistent profile.')
        if action=='retry':require(before['retry_available'],'Retry requires a previous failed profile boot; active or unrelated startup attempts are preserved.')
        else:require(not before['other_startup_pending'],'Startup is unconfirmed. After a failed profile boot, use profile retry explicitly.')
    command=GUARD
    if action=='off':
        # Keep every failed-boot marker. Other controls retain their own recovery
        # policy; disabling the bundle must not silently retry recording/timing.
        command+='rm -f "$state/tuning-profile"\nsync\n'
    else:
        command+=COMPATIBLE
        if action=='retry':
            command+=r'''
if test -e "$state/tuning-profile"; then exact "$state/tuning-profile" steady20-v1; fi
if test -e "$runtime" || test -L "$runtime"; then
 test -d "$runtime" && test ! -L "$runtime" || exit 1
 exact "$runtime/selection" fallback || exact "$runtime/selection" native
fi
test -f "$state/tuning-boot-pending" && test "$(wc -c < "$state/tuning-boot-pending")" -le 64 || exit 1
failed=$(cat "$state/tuning-boot-pending")
test -n "$failed" && test "$failed" != "$(cat /proc/sys/kernel/random/boot_id)" || exit 1
for name in recording capture; do
 if test -e "$state/$name-boot-pending"; then exact "$state/$name-boot-pending" "$failed"; fi
done
file=$(mktemp "$state/.tuning-setting.XXXXXX")
printf 'steady20-v1\n' > "$file"
sync
mv "$file" "$state/tuning-profile"
sync
# Clear only markers proven to belong to this failed bundle. Clear the master
# marker last: interruption retains fallback instead of authorizing a retry.
rm -f "$state/recording-boot-pending" "$state/capture-boot-pending"
sync
rm "$state/tuning-boot-pending"
sync
'''
        else:
            command+=r'''
for name in tuning recording capture; do test ! -e "$state/$name-boot-pending" && test ! -L "$state/$name-boot-pending" || exit 1; done
file=$(mktemp "$state/.tuning-setting.XXXXXX")
printf 'steady20-v1\n' > "$file"
sync
mv "$file" "$state/tuning-profile"
sync
'''
    ssh(target,command)
    after=status(target,ssh)
    require(after['configured']==desired,'Profile readback differs; inspect before rebooting.')
    if action=='retry':require(after['unconfirmed_boot']=='none','Profile retry readback is still unconfirmed.')
    return {**plan,'camera_changes':True,'saved_verified':True,'next_boot_frame_rate':after['next_boot_frame_rate']}
