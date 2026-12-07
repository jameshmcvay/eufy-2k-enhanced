#!/bin/sh
# Bounded automatic retry after a boot that ended before any health verdict, and
# after a vendor program that died early in start-up (startup-crash-recovery).
# Any other recorded refusal, a first-install trial or an unexpected state stays latched.
# A latched limit or crash clears itself, also within a bound, after a stable
# fallback boot; crashes come in clusters, so they wait longer.
# A camera Home has not paired runs stock without a failure being recorded
# (unpaired), and returns to the profile once Home has paired (paired).
set -eu
state=/data/eufy-streaming
decided=/tmp/eufy-boot-retry
boot=/proc/sys/kernel/random/boot_id
count="$state/boot-interrupted"
failed="$state/boot-failed"
rearmed="$state/boot-rearmed"
crashed="$state/boot-crashed"
limit=2
rounds=2
umask 077
bounded() { test -f "$1" && test ! -L "$1" && test "$(wc -c < "$1")" -le "$2"; }
present() { test -e "$1" || test -L "$1"; }
# bind_type from the vendor's own record: bit 0 the Eufy account, bit 1 Home.
bind_type() {
 resume=/userdata/user_info/homekit_resume.ini
 test -f "$resume" && test ! -L "$resume" && bounded "$resume" 4096 || return 1
 # The first bind_type line, and only a whole number on it.
 awk '/^bind_type[ \t]*=/ {v=$0; sub(/^bind_type[ \t]*=[ \t]*/,"",v); sub(/[ \t\r]*$/,"",v); if (v ~ /^[0-9]+$/) print v; exit}' "$resume"
}
home_paired() { case "$(bind_type)" in 2|3) return 0;; *) return 1;; esac; }
case "${1:-}" in
recover)
 awk '$2 == "/data" && $3 == "jffs2" && $4 ~ /(^|,)rw(,|$)/ {ok=1} END {exit !ok}' /proc/mounts || exit 0
 # One decision per boot; later callers keep whatever the first one left.
 mkdir "$decided" 2>/dev/null || exit 0
 test -d "$state" && test ! -L "$state" || exit 1
 bounded "$boot" 64
 current=$(cat "$boot")
 test -n "$current"
 if present "$state/trial"; then echo trial > "$decided/status"; exit 0; fi
 stale=
 # Dependent markers first; the master marker is removed last.
 for name in capture-boot-pending recording-boot-pending tuning-boot-pending boot-pending; do
  present "$state/$name" || continue
  bounded "$state/$name" 64
  previous=$(cat "$state/$name")
  test -n "$previous" && test "$previous" != "$current" || exit 1
  if present "$failed"; then
   bounded "$failed" 512
   IFS= read -r refused < "$failed" || refused=
   if test "$refused" = "$previous"; then
    test "$(sed -n 2p "$failed")" = startup-crash-recovery || { echo latched-refused > "$decided/status"; exit 0; }
    crash=1
   fi
  fi
  stale="$stale $name"
 done
 test -n "$stale" || exit 0
 if test "${crash:-0}" = 1; then
  crashes=0
  if present "$crashed"; then
   bounded "$crashed" 2
   crashes=$(cat "$crashed")
   case "$crashes" in 1|2) ;; *) exit 1;; esac
  fi
  if test "$crashes" -ge "$limit"; then echo latched-crash > "$decided/status"; exit 0; fi
  crashes=$((crashes+1))
  temporary=$(mktemp "$state/.boot-crashed.XXXXXX")
  echo "$crashes" > "$temporary"
  mv "$temporary" "$crashed"
  sync
  for name in $stale; do rm "$state/$name"; done
  sync
  echo "crash-retry-$crashes" > "$decided/status"
  exit 0
 fi
 attempts=0
 if present "$count"; then
  bounded "$count" 2
  attempts=$(cat "$count")
  case "$attempts" in 1|2) ;; *) exit 1;; esac
 fi
 if test "$attempts" -ge "$limit"; then echo latched-limit > "$decided/status"; exit 0; fi
 attempts=$((attempts+1))
 temporary=$(mktemp "$state/.boot-interrupted.XXXXXX")
 echo "$attempts" > "$temporary"
 mv "$temporary" "$count"
 sync
 for name in $stale; do rm "$state/$name"; done
 sync
 echo "retry-$attempts" > "$decided/status"
 ;;
verdict)
 # Only a boot that still owns a pending marker can be refused.
 current=$(cat "$boot")
 owned=0
 for name in capture-boot-pending recording-boot-pending tuning-boot-pending boot-pending; do
  if bounded "$state/$name" 64 && test "$(cat "$state/$name")" = "$current"; then owned=1; fi
 done
 test "$owned" = 1 || exit 0
 shift
 temporary=$(mktemp "$state/.boot-failed.XXXXXX")
 { echo "$current"; printf '%s\n' "$*" | awk '{print substr($0,1,200); exit}'; } > "$temporary"
 mv "$temporary" "$failed"
 sync
 ;;
rearm)
 # Reboots during a Wi-Fi outage, or a cluster of start-up crashes, can use up
 # the retries above. Once a latched boot has stayed up with a link, clear the
 # latch and reboot once to start the saved profile again.
 case "$(cat "$decided/status" 2>/dev/null || :)" in
  latched-limit) wait=600;;
  latched-crash) wait=1500;;
  *) exit 0;;
 esac
 mkdir "$decided/rearm" 2>/dev/null || exit 0
 used=0
 if present "$rearmed"; then
  bounded "$rearmed" 2
  used=$(cat "$rearmed")
  case "$used" in 1|2) ;; *) exit 1;; esac
 fi
 test "$used" -lt "$rounds" || exit 0
 trap '' HUP
 sleep 60
 main=$(pidof home_security)
 test -n "$main"
 sleep "$wait"
 test "$(pidof home_security)" = "$main"
 test "$(cat /sys/class/net/wlan0/carrier)" = 1
 awk '$2 == "/data" && $3 == "jffs2" && $4 ~ /(^|,)rw(,|$)/ {ok=1} END {exit !ok}' /proc/mounts
 for path in "$state/trial" "$state/.recording-config-lock" /userdata/user_info/.eufy-rtsp-config-lock /userdata/user_info/.eufy-motion-lock /tmp/eufy-update-*; do
  if present "$path"; then exit 1; fi
 done
 test -f "$state/tuning-profile" && test ! -L "$state/tuning-profile" || exit 1
 test "$(wc -c < /userdata/user_info/ota_label)" -eq 4
 test "$(md5sum /userdata/user_info/ota_label | awk '{print $1}')" = f1d3ff8443297732862df21dc4e57262
 current=$(cat "$boot")
 stale=
 for name in capture-boot-pending recording-boot-pending tuning-boot-pending boot-pending; do
  present "$state/$name" || continue
  bounded "$state/$name" 64
  previous=$(cat "$state/$name")
  test -n "$previous" && test "$previous" != "$current" || exit 1
  stale="$stale $name"
 done
 case "$stale " in *" tuning-boot-pending "*) ;; *) exit 1;; esac
 temporary=$(mktemp "$state/.boot-rearmed.XXXXXX")
 echo "$((used+1))" > "$temporary"
 mv "$temporary" "$rearmed"
 sync
 for name in $stale; do rm "$state/$name"; done
 rm -f "$count"
 sync
 echo rearmed > "$decided/status"
 reboot
 ;;
unpaired)
 # Succeeds only when the vendor's own record says Home has not paired this
 # camera. Removed from Home, the vendor program reboots outside its HomeKit
 # mode, which the profile is not built for and its health check refuses.
 value=$(bind_type) || exit 1
 case "$value" in 0|1) exit 0;; *) exit 1;; esac
 ;;
paired)
 # A stock boot chosen because Home had not paired leaves no failure behind.
 # Once Home has paired and the camera has stayed up, reboot once into the profile.
 # Only a boot the saved profile skipped for that reason, and only on the
 # record saying Home has paired; an unreadable record is not pairing.
 test "$(cat /tmp/eufy-tuning/status 2>/dev/null)" = homekit-unpaired || exit 0
 "$0" unpaired || exit 0
 mkdir -p "$decided"
 mkdir "$decided/paired" 2>/dev/null || exit 0
 trap '' HUP
 checks=0
 until home_paired; do
  checks=$((checks+1)); test "$checks" -le 2880 || exit 0
  sleep 30
 done
 main=$(pidof home_security)
 test -n "$main"
 # Home sets the camera up for a while after pairing.
 sleep 180
 home_paired || exit 0
 test "$(pidof home_security)" = "$main"
 for path in "$state/trial" "$state/.recording-config-lock" /userdata/user_info/.eufy-rtsp-config-lock /userdata/user_info/.eufy-motion-lock /tmp/eufy-update-*; do
  if present "$path"; then exit 1; fi
 done
 test -f "$state/tuning-profile" && test ! -L "$state/tuning-profile" || exit 0
 test "$(cat "$state/tuning-profile")" = steady20-v1 || exit 0
 test "$(wc -c < /userdata/user_info/ota_label)" -eq 4
 test "$(md5sum /userdata/user_info/ota_label | awk '{print $1}')" = f1d3ff8443297732862df21dc4e57262
 sync
 echo paired > "$decided/status"
 reboot
 ;;
settled)
 if present "$count" || present "$rearmed" || present "$crashed"; then rm -f "$count" "$rearmed" "$crashed"; sync; fi
 ;;
*) exit 2;;
esac
