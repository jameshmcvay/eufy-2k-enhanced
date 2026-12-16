#!/bin/sh
# Make the pan and tilt module available to this boot's start of the vendor program.
# Every boot counts as failed until the camera has confirmed itself: after two in a
# row the third starts without the module, and it stays off until the owner acts.
set -eu
state=/data/eufy-ptz
umask 077
[ -d "$state" ] && [ ! -L "$state" ] || exit 1
[ -f "$state/enabled" ] && [ ! -L "$state/enabled" ] || exit 0
cd "$state"
md5sum -c manifest.md5 >/dev/null 2>&1
failed=0
if [ -e pending ] || [ -L pending ]; then
    [ -f pending ] && [ ! -L pending ] || exit 1
    case "$(cat pending)" in 1) failed=1;; *) exit 1;; esac
fi
if [ "$failed" = 1 ]; then echo 2 > pending.new; else echo 1 > pending.new; fi
mv pending.new pending
sync
mkdir /tmp/eufy-ptz
cp ptz-control.so /tmp/eufy-ptz/ptz-control.so
