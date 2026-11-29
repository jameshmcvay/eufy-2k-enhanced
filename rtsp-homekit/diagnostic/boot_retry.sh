#!/bin/sh
# Bounded automatic retry after a boot that ended before any health verdict.
# A recorded refusal, a first-install trial or any unexpected state stays latched.
# A latched limit clears itself, also within a bound, after a stable fallback boot.
set -eu
state=/data/eufy-streaming
decided=/tmp/eufy-boot-retry
boot=/proc/sys/kernel/random/boot_id
count="$state/boot-interrupted"
failed="$state/boot-failed"
rearmed="$state/boot-rearmed"
limit=2
rounds=2
umask 077
bounded() { test -f "$1" && test ! -L "$1" && test "$(wc -c < "$1")" -le "$2"; }
present() { test -e "$1" || test -L "$1"; }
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
    echo latched-refused > "$decided/status"; exit 0
   fi
  fi
  stale="$stale $name"
 done
 test -n "$stale" || exit 0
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
 # The vendor program reboots while it has no Wi-Fi, which can use up the
 # retries above. Once a latched boot has stayed up with a link, clear the
 # latch and reboot once to start the saved profile again.
 test "$(cat "$decided/status" 2>/dev/null || :)" = latched-limit || exit 0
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
 sleep 600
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
settled)
 if present "$count" || present "$rearmed"; then rm -f "$count" "$rearmed"; sync; fi
 ;;
*) exit 2;;
esac
