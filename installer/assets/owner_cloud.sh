#!/bin/sh
# Owner policy: answer the vendor cloud names locally so requests fail at once.
set -eu
test -f /data/eufy-control/cloud-disabled || exit 0
names=/system/streaming-v1/cloud-hosts
hosts=/tmp/eufy-cloud-hosts
if awk '$2=="/etc/hosts" {found=1} END {exit !found}' /proc/mounts; then exit 0; fi
test -f "$names" || exit 1
test ! -L "$names" || exit 1
test ! -e "$hosts" || exit 1
test ! -L "$hosts" || exit 1
(umask 022; set -C; cat /etc/hosts "$names" > "$hosts")
mount -o bind "$hosts" /etc/hosts
echo 'Vendor cloud names disabled by owner policy.'
