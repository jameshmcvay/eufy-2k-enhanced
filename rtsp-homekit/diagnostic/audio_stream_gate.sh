#!/bin/sh
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
package=/system/streaming-v1
state=/data/eufy-streaming
runtime=/tmp/eufy-streaming
recording_frame_rate_selection() {
 # The only runtime rate is steady20's 20 fps.
 if test -e "$runtime/frame-rate" || test -L "$runtime/frame-rate"; then
  test -f "$runtime/frame-rate" && test ! -L "$runtime/frame-rate" || return 1
  test "$(wc -c < "$runtime/frame-rate")" -eq 3 && test "$(cat "$runtime/frame-rate")" = 20 || return 1
 fi
}
capture_cursor_selection() {
 cursor=0; capture_clock=0
 if test -e "$runtime/audio-cursor" || test -L "$runtime/audio-cursor"; then
  test -f "$runtime/audio-cursor" && test ! -L "$runtime/audio-cursor" || return 1
  test "$(wc -c < "$runtime/audio-cursor")" -eq 10 && test "$(cat "$runtime/audio-cursor")" = record-v1 || return 1
  capture_clock=1
  test -f "$package/audio-capture-cursor.so" && test ! -L "$package/audio-capture-cursor.so" || return 1
  # The cursor runs only with the rest of the steady20 selection.
  for selection in 'recorder-timing:timed-v1:9' 'rtsp-gop:25-v1:6' 'encoder-buffers:rtsp2:6' 'jpeg-source2:fs2:4'; do
   name=${selection%%:*}; rest=${selection#*:}; value=${rest%:*}; bytes=${rest##*:}
   test -f "$runtime/$name" && test ! -L "$runtime/$name" || return 1
   test "$(wc -c < "$runtime/$name")" -eq "$bytes" && test "$(cat "$runtime/$name")" = "$value" || return 1
  done
  test "$(cat "$runtime/audio-stream-mode")" = plain48 && test "$(cat "$runtime/video-codec")" = h265 || return 1
  test -f "$runtime/recording-persistent" && test ! -L "$runtime/recording-persistent" || return 1
  case "$(cat "$runtime/capture-mode")" in rtsp|video) ;; *) return 1;; esac
  recording_frame_rate_selection || return 1
  cursor=1
 fi
}
recording_source2_selection() {
 # steady20's snapshot route.
 if test -e "$runtime/jpeg-source2" || test -L "$runtime/jpeg-source2"; then
  test -f "$runtime/jpeg-source2" && test ! -L "$runtime/jpeg-source2" || return 1
  test "$(wc -c < "$runtime/jpeg-source2")" -eq 4 && test "$(cat "$runtime/jpeg-source2")" = fs2 || return 1
  test -f "$package/jpeg-source2.so" && test ! -L "$package/jpeg-source2.so" || return 1
 fi
}
recording_buffer_selection() {
 # steady20's RTSP-only slots; Home keeps its stock slot count.
 if test -e "$runtime/encoder-buffers" || test -L "$runtime/encoder-buffers"; then
  test -f "$runtime/encoder-buffers" && test ! -L "$runtime/encoder-buffers" || return 1
  test "$(wc -c < "$runtime/encoder-buffers")" -eq 6 && test "$(cat "$runtime/encoder-buffers")" = rtsp2 || return 1
 fi
}
timed_selection() {
 timed=0
 if test -e "$runtime/recorder-timing" || test -L "$runtime/recorder-timing"; then
  test -f "$runtime/recorder-timing" && test ! -L "$runtime/recorder-timing" || return 1
  test "$(wc -c < "$runtime/recorder-timing")" -eq 9 && test "$(cat "$runtime/recorder-timing")" = timed-v1 || return 1
  test "$(cat "$runtime/audio-stream-mode")" = plain48 || return 1
  test -f "$runtime/recording-persistent" && test ! -L "$runtime/recording-persistent" || return 1
  case "$(cat "$runtime/capture-mode")" in rtsp|video) ;; *) return 1;; esac
  recording_frame_rate_selection || return 1
  recording_buffer_selection || return 1
  recording_source2_selection || return 1
  timed=1
 fi
}
native_exit_receipt() {
 diagnostic="$runtime/capture-main-exit"
 test -f "$diagnostic" && test ! -L "$diagnostic" && test "$(wc -c < "$diagnostic")" -le 192 || return 1
   awk -F = -v returned="$1" -v maximum_age="${2:-4294967295}" '
    BEGIN {limit["main_exit_elapsed_ms"]=4294967295; limit["main_exit_kind"]=2;
      limit["main_exit_status"]=255}
    NF!=2 || !($1 in limit) || $2!~/^[0-9]+$/ || length($2)>10 {bad=1; next}
    {if(seen[$1]++ || $2>limit[$1]) bad=1; value[$1]=$2}
    END {if(bad || NR!=3 || value["main_exit_kind"]<1 || value["main_exit_elapsed_ms"]>maximum_age) exit 1;
      for(key in limit) {if(!seen[key]) exit 1}
      if(value["main_exit_kind"]==1 && value["main_exit_status"]!=returned) exit 1;
      if(value["main_exit_kind"]==2 && (value["main_exit_status"]<1 ||
        value["main_exit_status"]>64 || value["main_exit_status"]+128!=returned)) exit 1;
      for(key in limit) print key "=" value[key]}' "$diagnostic"
}
pre_main_exit_receipt() {
 # This launcher's verified constructor exit still returns generic failure 1.
 # An admission marker or supervised-main receipt belongs to a different path.
 test "$1" = 1 || return 1
 test ! -e "$runtime/capture-main-started" && test ! -L "$runtime/capture-main-started" || return 1
 test ! -e "$runtime/capture-main-exit" && test ! -L "$runtime/capture-main-exit" || return 1
 diagnostic="$runtime/capture-pre-main-exit"
 test -f "$diagnostic" && test ! -L "$diagnostic" && test "$(wc -c < "$diagnostic")" -le 192 || return 1
 awk -F = '
  BEGIN {limit["pre_main_exit_elapsed_ms"]=300000; limit["pre_main_exit_kind"]=2;
    limit["pre_main_exit_status"]=255}
  NF!=2 || !($1 in limit) || $2!~/^[0-9]+$/ || length($2)>10 {bad=1; next}
  {if(seen[$1]++ || $2>limit[$1]) bad=1; value[$1]=$2}
  END {if(bad || NR!=3 || value["pre_main_exit_kind"]<1 || value["pre_main_exit_status"]<1) exit 1;
    for(key in limit) {if(!seen[key]) exit 1}
    if(value["pre_main_exit_kind"]==2 && value["pre_main_exit_status"]>64) exit 1;
    for(key in limit) print key "=" value[key]}' "$diagnostic"
}
receipt() {
 # One bounded metadata file; never store media or SDK logs on internal flash.
 test ! -L "$state/audio-stream-last"
 umask 077
 temporary=$(mktemp "$state/.audio-receipt.XXXXXX")
 printf 'boot=%s\nstage=%s\n' "$(cat /proc/sys/kernel/random/boot_id)" "$1" > "$temporary"
 case "$1" in main-launch-returned-*)
  diagnostic="$runtime/capture-launch-failure"
  if test -f "$diagnostic" && test ! -L "$diagnostic" && test "$(wc -c < "$diagnostic")" -le 256; then
   # Preserve only the launcher's complete, bounded numeric schema. Native
   # process output and arbitrary file contents never enter internal flash.
   awk -F = '
    BEGIN {limit["launch_failure_stage"]=8; limit["launch_failure_elapsed_ms"]=3600000;
      limit["launch_failure_deadline"]=1; limit["launch_failure_signal"]=64;
      limit["launch_failure_errno_snapshot"]=4095}
    NF!=2 || !($1 in limit) || $2!~/^[0-9]+$/ || length($2)>7 {bad=1; next}
    {if(seen[$1]++ || $2>limit[$1]) bad=1; value[$1]=$2}
    END {if(bad || NR!=5 || value["launch_failure_stage"]<1) exit 1;
      for(key in limit) {if(!seen[key]) exit 1}
      for(key in limit) print key "=" value[key]}' "$diagnostic" >> "$temporary" || :
  fi
  native_exit_receipt "${1##*-}" >> "$temporary" || :
  pre_main_exit_receipt "${1##*-}" >> "$temporary" || :;;
 esac
 mv "$temporary" "$state/audio-stream-last"
 sync
}
recover_startup() (
 # A fresh verified native exit during the first five minutes, or a return
 # before the vendor program started, may select the existing
 # unconfirmed-profile fallback. Never relaunch media hardware in this boot or
 # reboot a confirmed running profile.
 test "${fresh_main_exit:-0}" = 1 && test "$1" -gt 0 || exit 0
 test -f "$runtime/recording-persistent" && test ! -L "$runtime/recording-persistent" || exit 0
 # A vendor program that ran and died is a crash, which boot-retry.sh retries
 # within its own bound; a return before it ran is refused as before.
 kind=crash-
 if ! native_exit_receipt "$1" 300000 >/dev/null; then
  kind=
  test "${fresh_pre_main_exit:-0}" = 1 || exit 0
  # Without an admission marker or a supervised-main receipt the vendor
  # program never ran, so nothing has started Wi-Fi or the watchdog.
  for marker in capture-main-started capture-main-exit; do
   test ! -e "$runtime/$marker" && test ! -L "$runtime/$marker" || exit 0
  done
 fi
 # A completed/retired boot is not a recovery request. Preserve its original
 # exit status, including signals, without entering the reboot transaction.
 test -f "$state/recording-boot-pending" && test ! -L "$state/recording-boot-pending" || exit 0
 test "$(cat "$runtime/status" 2>/dev/null || :)" != confirmed || exit 0
 recovery=startup
 test -f "$state/recording-boot-pending" && test ! -L "$state/recording-boot-pending" || exit 1
 test "$(wc -c < "$state/recording-boot-pending")" -le 64
 test "$(cat "$state/recording-boot-pending")" = "$(cat /proc/sys/kernel/random/boot_id)"
 test "$(cat "$runtime/status" 2>/dev/null || :)" != confirmed
 test ! -e /userdata/user_info/.eufy-rtsp-config-lock
 test ! -L /userdata/user_info/.eufy-rtsp-config-lock
 test ! -e /userdata/user_info/.eufy-motion-lock
 test ! -L /userdata/user_info/.eufy-motion-lock
 test "$(wc -c < /userdata/user_info/ota_label)" -eq 4
 test "$(md5sum /userdata/user_info/ota_label | awk '{print $1}')" = f1d3ff8443297732862df21dc4e57262
 test "$(cat "$package/recording-version")" = 1
 test -d /proc/1
 # The pending marker selects fallback on the next boot; consumed trial
 # requests cannot repeat. An exclusive RAM marker forbids same-boot replay.
 test ! -e "$runtime/startup-recovery-attempted" && test ! -L "$runtime/startup-recovery-attempted"
 recovery_dir="$runtime/$recovery-recovery-attempted"
 mkdir "$recovery_dir"
 set -f
 found=
 supervisor=
 # Glob expansion is needed only for the fixed proc inventory, not argv.
 set +f
 for entry in /proc/[0-9]*/exe; do
  set -f
  executable=$(readlink "$entry" 2>/dev/null || :)
  test "$executable" != /system/bin/home_security
  test "$executable" = "$package/recording-tool" || continue
  pid=${entry%/exe}; pid=${pid##*/}
  args=$(tr '\000' '\n' < "/proc/$pid/cmdline")
  set -- $args
  test "$#" = 7 && test "$1" = "$package/recording-tool" || exit 1
  case "$2" in run|resume|supervise) ;; *) exit 1;; esac
  case "$3" in ''|*[!0-9]*) exit 1;; esac
  if test "$2" = supervise; then
   test -z "$supervisor"; supervisor=/proc/$pid/fd/$3
  else
   test -z "$found"; found=/proc/$pid/fd/$3
  fi
 done
 if test -n "$supervisor"; then found=$supervisor; fi
 # stop-map validates the anonymous mapping and waits for the writer to drain
 # and release its file lock. Failure forbids reboot.
 if test -n "$found"; then "$package/recording-tool" stop-map "$found"; fi
 printf 'writer-released\n' > "$recovery_dir/state"
 # This reboot is a chosen fallback, not an interruption to retry.
 if test -x "$package/boot-retry.sh" && test ! -L "$package/boot-retry.sh"; then
  "$package/boot-retry.sh" verdict "$recovery-${kind}recovery" || :
 fi
 sync
 reboot
)
case "${1:-}" in
cursor)
 capture_cursor_selection
 ;;
timing)
 timed_selection
 test "$timed" = 1
 ;;
prepare)
 test ! -L "$state/recording-mode"
 test -e "$state/recording-mode" || exit 0
 test -f "$state/recording-mode" && test "$(wc -c < "$state/recording-mode")" -le 16
 case "$(cat "$state/recording-mode")" in native) exit 0;; plain) ;; *) exit 1;; esac
 test "$(cat "$package/recording-version")" = 1
 # An unconfirmed previous start selects normal streaming on subsequent boots.
 # Keep the saved setting and marker visible; only an explicit setting change
 # can retry it. Never loop through an unsuccessful profile automatically.
 if test -e "$state/recording-boot-pending" || test -L "$state/recording-boot-pending"; then
  echo previous-unconfirmed-recording > "$runtime/recording-fallback"
  exit 0
 fi
 # The owned Home sender admits only a timed launch; without one, stream normally.
 if test -e "$package/home-sender-owned.so" &&
    { test -z "${2:-}" || test "$(cat "$package/capture-version" 2>/dev/null || :)" != 2; }; then
  echo timing-unavailable > "$runtime/recording-fallback"
  exit 0
 fi
 trap 'code=$?; test "$code" = 0 || receipt prepare-failed-$code' EXIT
 retention=off
 clips=continuous
 test ! -e "$state/.recording-config-lock"
 test ! -L "$state/recording-retention"
 if test -e "$state/recording-retention"; then
  test -f "$state/recording-retention" && test "$(wc -c < "$state/recording-retention")" -le 16
  retention=$(cat "$state/recording-retention")
 fi
 case "$retention" in off) ;; oldest) test "$(cat "$package/retention-version")" = 1;; *) exit 1;; esac
 test ! -L "$state/recording-clips"
 if test -e "$state/recording-clips"; then
  test -f "$state/recording-clips" && test "$(wc -c < "$state/recording-clips")" -le 16
  clips=$(cat "$state/recording-clips")
 fi
 case "$clips" in continuous|events) ;; *) exit 1;; esac
 test ! -e "$state/boot-pending"
 test ! -e "$state/trial"
 test ! -e "$state/capture-next-boot"
 test -f "$state/enabled"
 test ! -e "$state/disabled"
 test "$(cat "$package/audio-stream-version")" = 3
 test "$(wc -c < /userdata/user_info/ota_label)" -eq 4
 test "$(md5sum /userdata/user_info/ota_label | awk '{print $1}')" = f1d3ff8443297732862df21dc4e57262
 (cd "$package" && md5sum -c manifest.md5 >/dev/null)
 receipt validated
 test ! -L "$state/audio-stream-progress"
 temporary=$(mktemp "$state/.audio-progress.XXXXXX")
 printf 'boot=%s\n' "$(cat /proc/sys/kernel/random/boot_id)" > "$temporary"
 mv "$temporary" "$state/audio-stream-progress"
 sync
 test ! -L "$state/recording-boot-pending"
 temporary=$(mktemp "$state/.recording-boot.XXXXXX")
 cat /proc/sys/kernel/random/boot_id > "$temporary"
 mv "$temporary" "$state/recording-boot-pending"
 sync
 : > "$runtime/recording-persistent"
 umask 077
 (set -C; echo "$retention" > "$runtime/recording-retention")
 (set -C; echo "$clips" > "$runtime/recording-clips")
 (set -C; echo plain48 > "$runtime/audio-stream-mode")
 receipt recovery-armed
 ;;
main)
 # A pre-existing receipt can never authorize a reboot for this invocation.
 fresh_main_exit=0
 if test ! -e "$runtime/capture-main-exit" && test ! -L "$runtime/capture-main-exit"; then fresh_main_exit=1; fi
 fresh_pre_main_exit=0
 if test ! -e "$runtime/capture-pre-main-exit" && test ! -L "$runtime/capture-pre-main-exit" &&
    test ! -e "$runtime/capture-launch-failure" && test ! -L "$runtime/capture-launch-failure" &&
    test ! -e "$runtime/capture-main-started" && test ! -L "$runtime/capture-main-started"; then fresh_pre_main_exit=1; fi
 unset EUFY_AUDIO_CAPTURE_CLOCK EUFY_AUDIO_CAPTURE_CURSOR EUFY_HEVC_GOP EUFY_MP4_TIMED EUFY_JPEG_SOURCE2 EUFY_PLAIN_SD EUFY_VIDEO_CODEC EUFY_MP4_RETENTION EUFY_MP4_LAYOUT EUFY_ENCODER_BUFFERS EUFY_MOTION_CACHE EUFY_NS48 EUFY_VIDEO_EARLY_RELEASE EUFY_HOMEKIT_TALK EUFY_RTSP_RESOLUTION
 timed_selection
 capture_cursor_selection
 if test "$cursor" = 1; then EUFY_AUDIO_CAPTURE_CURSOR=observe-v1; export EUFY_AUDIO_CAPTURE_CURSOR; fi
 if test "$capture_clock" = 1; then EUFY_AUDIO_CAPTURE_CLOCK=interval-v1; export EUFY_AUDIO_CAPTURE_CLOCK; fi
 if test "$timed" = 1; then EUFY_MP4_TIMED=1; export EUFY_MP4_TIMED; fi
 if test -f "$runtime/video-codec"; then
  EUFY_VIDEO_CODEC=$(cat "$runtime/video-codec")
  case "$EUFY_VIDEO_CODEC" in h264|h265) ;; *) exit 1;; esac
  if test "$EUFY_VIDEO_CODEC" = h265; then test "$(cat "$runtime/audio-stream-mode")" = plain48; fi
  export EUFY_VIDEO_CODEC
 fi
 if test -e "$runtime/rtsp-gop" || test -L "$runtime/rtsp-gop"; then
  test -f "$runtime/rtsp-gop" && test ! -L "$runtime/rtsp-gop" || exit 1
  test "$(wc -c < "$runtime/rtsp-gop")" -eq 6 && test "$(cat "$runtime/rtsp-gop")" = 25-v1 || exit 1
  test "$(cat "$runtime/audio-stream-mode")" = plain48 && test "${EUFY_VIDEO_CODEC:-}" = h265 || exit 1
  test -f "$runtime/recording-persistent" && test ! -L "$runtime/recording-persistent" || exit 1
  case "$(cat "$runtime/capture-mode")" in rtsp|video) ;; *) exit 1;; esac
  recording_frame_rate_selection || exit 1
  recording_buffer_selection || exit 1
  recording_source2_selection || exit 1
  EUFY_HEVC_GOP=25-v1
  export EUFY_HEVC_GOP
 fi
 if test -e "$runtime/encoder-buffers" || test -L "$runtime/encoder-buffers"; then
  test ! -L "$runtime/encoder-buffers"
  test -f "$runtime/encoder-buffers" && test "$(wc -c < "$runtime/encoder-buffers")" -le 6
  test "$(cat "$runtime/audio-stream-mode")" = plain48
  EUFY_ENCODER_BUFFERS=$(cat "$runtime/encoder-buffers")
  test "$EUFY_ENCODER_BUFFERS" = rtsp2
  export EUFY_ENCODER_BUFFERS
 fi
 # Keep the complete launcher argv for both direct audio and recorder handoff.
 launcher=$2
 set -- "$package/$launcher" launch-audio48
 if test -f "$runtime/capture-mode"; then
  test "$(cat "$package/audio-capture-version")" = 1
  capture=$(cat "$runtime/capture-mode")
  case "$capture" in rtsp|video) ;; *) exit 1;; esac
  set -- "$package/$launcher" launch-audio48-capture "$capture"
 fi
 if test -e "$runtime/jpeg-source2" || test -L "$runtime/jpeg-source2"; then
  test -f "$runtime/jpeg-source2" && test ! -L "$runtime/jpeg-source2" || exit 1
  test "$(wc -c < "$runtime/jpeg-source2")" -le 4
  test "$(cat "$runtime/jpeg-source2")" = fs2
  test "$(cat "$runtime/audio-stream-mode")" = plain48
  EUFY_JPEG_SOURCE2=fs2-probe-v1
  export EUFY_JPEG_SOURCE2
 fi
 # HomeKit Talk trial: armed over SSH, used for the rest of this boot only.
 if test -e "$state/homekit-talk-trial" || test -L "$state/homekit-talk-trial"; then
  mv "$state/homekit-talk-trial" "$runtime/homekit-talk"
  sync
 fi
 # Otherwise the setting saved by eufyctl talk, read at every start-up.
 talk=
 if test -e "$runtime/homekit-talk" || test -L "$runtime/homekit-talk"; then
  talk=$runtime/homekit-talk
 elif test -e "$state/homekit-talk" || test -L "$state/homekit-talk"; then
  talk=$state/homekit-talk
 fi
 if test -n "$talk"; then
  test -f "$talk" && test ! -L "$talk" || exit 1
  test "$(wc -c < "$talk")" -le 10 || exit 1
  EUFY_HOMEKIT_TALK=$(cat "$talk")
  case "$EUFY_HOMEKIT_TALK" in count-v1|play-v1|play24-v1) ;; *) exit 1;; esac
  test "$talk" = "$runtime/homekit-talk" || test "$EUFY_HOMEKIT_TALK" = play24-v1 || exit 1
  export EUFY_HOMEKIT_TALK
 fi
 # Home re-reads the accessory only when its configuration number rises, so
 # raise it once each time the Speaker appears or goes.
 speaker=off
 test -z "${EUFY_HOMEKIT_TALK:-}" || speaker=on
 if test -e "$state/homekit-refresh-auto"; then
  rm -f "$state/homekit-refresh-trial" "$state/homekit-refresh-auto"
 fi
 published=
 if test -f "$state/homekit-talk-published" && test ! -L "$state/homekit-talk-published"; then
  published=$(cat "$state/homekit-talk-published")
 fi
 if test "$speaker" != "${published:-off}"; then
  (umask 077 && printf '1\n' > "$state/.homekit-refresh.new" &&
   mv "$state/.homekit-refresh.new" "$state/homekit-refresh-trial" &&
   : > "$state/homekit-refresh-auto" &&
   printf '%s\n' "$speaker" > "$state/.homekit-published.new" &&
   mv "$state/.homekit-published.new" "$state/homekit-talk-published") || exit 1
  sync
 fi
 # RTSP and SD resolution saved by eufyctl resolution; 1080p without it.
 if test -e "$state/rtsp-resolution" || test -L "$state/rtsp-resolution"; then
  test -f "$state/rtsp-resolution" && test ! -L "$state/rtsp-resolution" || exit 1
  test "$(wc -c < "$state/rtsp-resolution")" -le 8 || exit 1
  EUFY_RTSP_RESOLUTION=$(cat "$state/rtsp-resolution")
  case "$EUFY_RTSP_RESOLUTION" in 2k-1[0-9]00|2k-2000) ;; *) exit 1;; esac
  # 2K takes video memory that HomeKit spares only at 1080p.
  if test "$(cat "$runtime/quality" 2>/dev/null || :)" = balanced; then
   export EUFY_RTSP_RESOLUTION
   # What this boot serves, for ONVIF.
   printf '%s\n' "$EUFY_RTSP_RESOLUTION" > "$runtime/rtsp-resolution"
  else
   unset EUFY_RTSP_RESOLUTION; rm -f "$runtime/rtsp-resolution"
  fi
 else
  rm -f "$runtime/rtsp-resolution"
 fi
 receipt main-starting
 code=0
 test "$(cat "$runtime/audio-stream-mode")" = plain48
 EUFY_MP4_RETENTION=$(cat "$runtime/recording-retention")
 case "$EUFY_MP4_RETENTION" in off) ;; oldest) test "$(cat "$package/retention-version")" = 1;; *) exit 1;; esac
 export EUFY_MP4_RETENTION
 # Native SD admission stays off only during this process lifetime.
 EUFY_PLAIN_SD=1; export EUFY_PLAIN_SD
 # The writer checks the real SD mount and keeps 256 MiB free; no fallback.
 # Each service launch needs a fresh namespace, including within one boot.
 # Files still use exclusive creation: a collision can never overwrite media.
 run_id=$(cat /proc/sys/kernel/random/uuid)
 test "${#run_id}" = 36
 case "$run_id" in *[!0-9a-f-]*) exit 1;; esac
 # Plain recording writes into the vendor's folders: all the time into
 # video/continue, or only around motion into Camera00.
 EUFY_MP4_LAYOUT=$(cat "$runtime/recording-clips" 2>/dev/null || echo continuous)
 case "$EUFY_MP4_LAYOUT" in continuous|events) ;; *) EUFY_MP4_LAYOUT=continuous;; esac
 export EUFY_MP4_LAYOUT
 EUFY_MP4_BOOT_GATE=1 "$package/recording-tool" launch "$package/recording-tool" \
  /media/mmcblk0p1 /dev/mmcblk0p1 "record-$run_id" 30 \
  "$@" || code=$?
 case "$code" in *[!0-9]*) exit 1;; esac
 receipt main-launch-returned-$code
 recover_startup "$code"
 exit "$code"
 ;;
check)
 timed_selection
 capture_cursor_selection
 main=$2
 case "$main" in ''|*[!0-9]*) exit 1;; esac
 grep -q '/system/streaming-v1/audio-dispatch48.so' "/proc/$main/maps"
 if test "$cursor" = 1; then
  grep -q '/system/streaming-v1/audio-capture-cursor.so' "/proc/$main/maps"
  awk -F '[,:{}]' '{for(i=1;i<=NF;i++){
   if($i=="\"audio_cursor_installed\""){a++;av=$(i+1)}
   if($i=="\"audio_cursor_initialized\""){b++;bv=$(i+1)}
   if($i=="\"audio_cursor_error\""){c++;cv=$(i+1)}
   if($i=="\"audio_cursor_valid\""){d++;dv=$(i+1)}
   if($i=="\"audio_cursor_collisions\""){e++;ev=$(i+1)}
  }} END {exit !(a==1&&av==1&&b==1&&bv==1&&c==1&&cv==0&&d==1&&dv>0&&e==1&&ev==0)}' /tmp/eufy-audio48-status.json
 fi
 test "$(cat "$runtime/audio-stream-mode")" = plain48
 storage_wait=0
 if test -e "$package/recording-storage-wait-version" || test -L "$package/recording-storage-wait-version"; then
  test -f "$package/recording-storage-wait-version" && test ! -L "$package/recording-storage-wait-version"
  test "$(wc -c < "$package/recording-storage-wait-version")" -eq 2
  test "$(cat "$package/recording-storage-wait-version")" = 1
  storage_wait=1
 fi
 # boot.sh invokes check only after its encoder configure step succeeds.
 # The writer waits for this RAM-only handshake as well as the real SD mount.
 test ! -L "$runtime/recording-profile-ready"
 if test ! -f "$runtime/recording-profile-ready"; then
  (umask 077; set -C; : > "$runtime/recording-profile-ready")
 fi
 expected_codec=0
 if test "$(cat "$runtime/video-codec" 2>/dev/null || :)" = h265; then expected_codec=2; fi
 values() {
  awk -v storage_wait="$storage_wait" -v capture_clock="$capture_clock" -v timed="$timed" -v codec="$expected_codec" -F '[,:{}]' '{for(i=1;i<=NF;i++){
   if($i=="\"frames\"") f=$(i+1);
   if($i=="\"native_sd_blocked\""){pn++;ps=$(i+1)}
   if($i=="\"lc48_packets\"") l=$(i+1);
   if($i=="\"eld24_packets\"") e=$(i+1);
   if($i=="\"eld16_packets\"") e16=$(i+1);
   if($i=="\"live_idle_frames\"") idle=$(i+1);
   if($i=="\"errors\""){n++;err=$(i+1)}
   if($i=="\"recording_attached\"") attached=$(i+1);
   if($i=="\"recording_codec\""){cn++;cv=$(i+1)}
   if($i=="\"recording_error\""){rn++;re=$(i+1)}
   if($i=="\"recording_video_frames\"") rv=$(i+1);
   if($i=="\"recording_video_seen\""){vn++;vs=$(i+1)}
   if($i=="\"recording_worker_error\""){wen++;we=$(i+1)}
   if($i=="\"recording_stop_requested\""){srn++;sr=$(i+1)}
   if($i=="\"recording_producers_stopped\""){psn++;pst=$(i+1)}
   if($i=="\"recorder_heartbeat_seen_ms\""){hbn++;hb=$(i+1)}
   if($i=="\"recording_worker_state\"") rs=$(i+1);
   if($i=="\"recording_worker_stalled\""){wn++;ws=$(i+1)}
   if($i=="\"recording_storage_state\""){sn++;ss=$(i+1)}
   if($i=="\"recording_ordered_stop\""){tn++;ts=$(i+1)}
   if($i=="\"recording_capture_clock\""){ccn++;cc=$(i+1)}
   if($i=="\"capture_known_frames\""){ckn++;ck=$(i+1)}
   if($i=="\"capture_invalid_frames\""){cin++;ci=$(i+1)}
   if($i=="\"capture_unanchored_frames\""){cun++;cu=$(i+1)}
   if($i=="\"capture_emitted_packets\""){cen++;ce=$(i+1)}
   if($i=="\"recording_discarded_packets\""){cdn++;cd=$(i+1)}
  }} END{
   if(n!=1||err||f<=0||l<=0||(e<=0&&e16<=0&&idle<=0))exit 1;
   waiting=storage_wait&&ss==2&&(rs==6||rs==2);
   if(rn!=1||re||attached!=1||wn!=1||ws||sn!=1)exit 1;
   if(!waiting&&(rv<=0||rs!=2||ss!=1))exit 1;
   if(storage_wait&&(vn!=1||vs<=0||wen!=1||we||srn!=1||sr||psn!=1||pst))exit 1;
   if(waiting&&(hbn!=1||hb<=0))exit 1;
   if(pn!=1||ps!=1)exit 1;
   if(timed&&(tn!=1||ts!=1))exit 1;
   if(codec&&(cn!=1||cv!=codec))exit 1;
   if(capture_clock&&(ccn!=1||cc!=1||ckn!=1||ck<=0||cin!=1||ci||cun!=1||cu||cen!=1||(!waiting&&ce<=0)||cdn!=1||cd))exit 1;
   if(storage_wait)printf "%u:%u\n",f,vs;else print f
  }' /tmp/eufy-audio48-status.json
 }
 if test -f "$runtime/capture-mode"; then
  capture=$(cat "$runtime/capture-mode")
  case "$capture" in rtsp|video) ;; *) exit 1;; esac
  launcher=streaming-launch
  if test "$(cat "$runtime/quality" 2>/dev/null || :)" = balanced; then launcher=streaming-launch-balanced; fi
  case "$(cat "$runtime/frame-rate" 2>/dev/null || :)" in
   ''|25) ;;
   20) launcher="$launcher-fps20";;
   *) exit 1;;
  esac
  "$package/$launcher" inspect-capture "$main" "$capture" > "$runtime/capture.json"
 fi
 if test -e "$runtime/jpeg-source2" || test -L "$runtime/jpeg-source2"; then
  test -f "$runtime/jpeg-source2" && test ! -L "$runtime/jpeg-source2" || exit 1
  test "$(wc -c < "$runtime/jpeg-source2")" -le 4
  test "$(cat "$runtime/jpeg-source2")" = fs2
  "$package/camera-load" jpeg-source2 "$main" > "$runtime/jpeg-source2.json"
 fi
 before=$(values)
 sleep 3
 after=$(values)
 if test "$storage_wait" = 1; then
  test "${after%%:*}" -gt "${before%%:*}"
  test "${after#*:}" -gt "${before#*:}"
 else test "$after" -gt "$before"; fi
 ;;
*) exit 2;;
esac
