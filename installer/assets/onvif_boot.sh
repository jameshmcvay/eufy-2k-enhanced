#!/bin/sh
# Optional package on internal flash; failure never blocks camera/SSH startup.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
state=/data/eufy-onvif
[ -d "$state" ] && [ ! -L "$state" ] && [ -f "$state/enabled" ] || exit 0
[ ! -L "$state/enabled" ] && [ ! -L "$state/service.sh" ] && [ ! -L "$state/manifest.md5" ]
cd "$state"
md5sum -c manifest.md5 >/dev/null 2>&1
exec ./service.sh
