#!/bin/sh
# Opt-in persistence for the exact reviewed HEVC/48 kHz/plain-SD composition.
# Latch before preparation consumes requests or creates pending markers.
# The vendor sensor/audio loader can run later, from native startup.
set -eu
state=/data/eufy-streaming
package=/system/streaming-v1
runtime=/tmp/eufy-tuning
stream=/tmp/eufy-streaming
driver=/tmp/eufy-audio-driver
boot=/proc/sys/kernel/random/boot_id
setting="$state/tuning-profile"
pending="$state/tuning-boot-pending"
umask 077
exact() {
 test -f "$1" && test ! -L "$1" &&
 test "$(wc -c < "$1")" -eq "$((${#2}+1))" && test "$(cat "$1")" = "$2"
}
boot_matches() {
 test -f "$runtime/boot" && test ! -L "$runtime/boot" &&
 test "$(wc -c < "$runtime/boot")" -le 64 &&
 test "$(cat "$runtime/boot")" = "$(cat "$boot")"
}
selection() {
 test -d "$runtime" && test ! -L "$runtime" && boot_matches || return 1
 for value in native steady20-v1 fallback; do
  if exact "$runtime/selection" "$value"; then echo "$value"; return 0; fi
 done
 return 1
}
record_choice() {
 printf '%s\n' "$1" > "$runtime/selection"
 printf '%s\n' "$2" > "$runtime/status"
}
driver_admissible() {
 # Preparation/exec can precede sensor initialization. Absence is allowed only
 # before the audio loader starts; confirmation always requires its receipt.
 if test ! -e "$driver" && test ! -L "$driver"; then
  test ! -e /sys/module/audio
 else
  # rcS launches sensor loading and app_init concurrently. The loader creates
  # this directory before choosing/patching/loading its module. Wait for its
  # receipt rather than rejecting that legitimate intermediate state.
  count=0
  while test "$count" -lt 30; do
   test -d "$driver" && test ! -L "$driver" || return 1
   if exact "$driver/status" empty-v1; then return 0; fi
   if test -e "$driver/status" || test -L "$driver/status"; then
    exact "$driver/status" loading-trial || return 1
   fi
   count=$((count+1)); sleep 1
  done
  return 1
 fi
}
composition() {
 test "$(selection)" = steady20-v1 || return 1
 driver_admissible || return 1
 exact "$stream/tuning-profile" steady20-v1 || return 1
 test -f "$stream/prepared" && test ! -L "$stream/prepared" || return 1
 test -f "$stream/recording-persistent" && test ! -L "$stream/recording-persistent" || return 1
 test -f "$stream/capture-persistent" && test ! -L "$stream/capture-persistent" || return 1
 for entry in 'audio-stream-mode:plain48' 'video-codec:h265' 'capture-mode:rtsp' 'frame-rate:20' 'audio-cursor:record-v1' 'recorder-timing:timed-v1' 'rtsp-gop:25-v1' 'encoder-buffers:rtsp2' 'jpeg-source2:fs2'; do
  exact "$stream/${entry%%:*}" "${entry#*:}" || return 1
 done
 if test -e "$pending" || test -L "$pending"; then
  exact "$pending" "$(cat "$boot")" || return 1
 else
  exact "$runtime/status" confirmed || return 1
 fi
}
case "${1:-}" in
choose|driver)
 # Both rcS children can arrive here at once. Only the lock owner can create
 # the decision; the other reads it after publication. Never remove a stale
 # lock or overwrite an incomplete selection within this boot.
 choice_lock=/tmp/eufy-tuning-select-lock
 count=0
 until mkdir "$choice_lock" 2>/dev/null; do
  test -d "$choice_lock" && test ! -L "$choice_lock" || exit 1
  count=$((count+1)); test "$count" -lt 30 || exit 1
  sleep 1
 done
 trap 'rmdir "$choice_lock"' EXIT
 # Clear an interrupted boot's markers before they are read as a failure.
 if test -x "$package/boot-retry.sh" && test ! -L "$package/boot-retry.sh"; then
  "$package/boot-retry.sh" recover || :
 fi
 (
 # Reuse the early decision. In particular, this boot's recording/capture
 # markers must not be reinterpreted as a previous failed startup.
 if test -e "$runtime" || test -L "$runtime"; then
  selected=$(selection)
  case "$selected" in
   steady20-v1)
    exact "$pending" "$(cat "$boot")"
    (cd "$package" && md5sum -c manifest.md5 >/dev/null)
    echo empty-v1;;
   native|fallback) echo stock;;
  esac
  exit 0
 fi
 if test ! -e "$setting" && test ! -L "$setting"; then echo stock; exit 0; fi
 test -d "$state" && test ! -L "$state" || exit 1
 awk '$2 == "/data" && $3 == "jffs2" && $4 ~ /(^|,)rw(,|$)/ {ok=1} END {exit !ok}' /proc/mounts
 mkdir "$runtime"
 trap 'code=$?; if test "$code" != 0; then record_choice fallback selection-refused; fi' EXIT
 test -f "$boot" && test ! -L "$boot" && test "$(wc -c < "$boot")" -le 64 || exit 1
 cat "$boot" > "$runtime/boot"
 exact "$setting" steady20-v1
 exact "$package/tuning-profile-version" 1
 exact "$package/capture-priority-version" 1
 (cd "$package" && md5sum -c manifest.md5 >/dev/null)
 for name in tuning-boot-pending boot-pending recording-boot-pending capture-boot-pending; do
  if test -e "$state/$name" || test -L "$state/$name"; then
   record_choice fallback previous-unconfirmed-boot; echo stock; exit 0
  fi
 done
 # Not paired with Home: stock for this boot, and no pending marker, so the
 # profile returns on the first boot after Home has paired.
 if test -x "$package/boot-retry.sh" && test ! -L "$package/boot-retry.sh" && "$package/boot-retry.sh" unpaired; then
  record_choice fallback homekit-unpaired; echo stock; exit 0
 fi
 for name in .recording-config-lock; do
  test ! -e "$state/$name" && test ! -L "$state/$name" || exit 1
 done
 for path in /userdata/user_info/.eufy-rtsp-config-lock /userdata/user_info/.eufy-motion-lock; do
  test ! -e "$path" && test ! -L "$path" || exit 1
 done
 # Existing codec/audio controls remain independent. A stored HEVC tuning
 # choice becomes inactive on a different pipeline, without changing it back.
 if ! exact "$state/recording-mode" plain || ! exact "$state/video-codec" h265 ||
    ! exact "$state/capture-mode" rtsp || test ! -f "$state/enabled" || test -L "$state/enabled" ||
    test -e "$state/disabled" || test -L "$state/disabled" ||
    test -e "$state/trial" || test -L "$state/trial"; then
  record_choice native settings-incompatible; echo stock; exit 0
 fi
 # A pending timing or audio-driver trial takes this boot. Consume nothing
 # here: boot.sh and the driver loader own those requests.
 for request in "$state/capture-next-boot" "$state/audio-driver-next-boot"; do
  if test -e "$request" || test -L "$request"; then
   record_choice native one-boot-request; echo stock; exit 0
  fi
 done
 test "$(wc -c < /userdata/user_info/ota_label)" -eq 4
 test "$(md5sum /userdata/user_info/ota_label | awk '{print $1}')" = f1d3ff8443297732862df21dc4e57262
 temporary=$(mktemp "$state/.tuning-boot.XXXXXX")
 trap 'code=$?; rm -f "$temporary"; if test "$code" != 0; then record_choice fallback selection-refused; fi' EXIT
 cat "$boot" > "$temporary"
 mv "$temporary" "$pending"
 sync
 record_choice steady20-v1 awaiting-health
 echo empty-v1
 )
 ;;
select)
 if test ! -e "$runtime" && test ! -L "$runtime" && test ! -e "$setting" && test ! -L "$setting"; then
  echo native; exit 0
 fi
 selected=$(selection)
 case "$selected" in
  native) echo native;;
  fallback) exit 1;;
  steady20-v1)
   driver_admissible
   exact "$pending" "$(cat "$boot")"
   echo steady20-v1;;
 esac
 ;;
verify)
 # Prepared ordinary profiles remain independent. A selected bundle must
 # still be complete immediately before launching either native process.
 if test ! -e "$runtime" && test ! -L "$runtime"; then
  test ! -e "$stream/tuning-profile" && test ! -L "$stream/tuning-profile"
  exit $?
 fi
 case "$(selection)" in
  native) test ! -e "$stream/tuning-profile" && test ! -L "$stream/tuning-profile";;
  steady20-v1) composition;;
  *) exit 1;;
 esac
 ;;
confirm)
 exact "$driver/status" empty-v1
 composition
 exact "$stream/capture-status" persistent-confirmed
 if test -e "$pending" || test -L "$pending"; then
  exact "$pending" "$(cat "$boot")"
  # Called only after the existing advancing-media and hook checks pass.
  rm "$pending"
  sync
 else
  exact "$runtime/status" confirmed
 fi
 echo confirmed > "$runtime/status"
 ;;
*) exit 2;;
esac
