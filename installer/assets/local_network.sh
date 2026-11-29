#!/bin/sh
# Camera-only routing policy. IPv4 private LAN + link-local discovery; IPv6 off.
# This is routing isolation, not an adversarial firewall against a trusted LAN proxy.
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
state=/data/eufy-control
runtime=/tmp/eufy-local-only
lock=/tmp/eufy-network-lock
table=246
priority=24600
# Throw routes fall through to the normal DHCP-managed routing table. They do
# not refer to wlan0, so interface recreation cannot delete the LAN exceptions.
destinations='10.0.0.0/8 172.16.0.0/12 192.168.0.0/16 169.254.0.0/16 224.0.0.0/24 239.255.255.250/32 255.255.255.255/32'
resolver=/tmp/resolv.conf
dhcp_hook=/usr/share/udhcpc/default.script
mode=${1:-status}
umask 077
fail() { echo "$1" >&2; exit 1; }
valid_subnet() {
    printf '%s\n' "$1" | awk -F '[./]' 'NF!=5 {exit 1} {for(i=1;i<=5;i++) if($i!~/^[0-9]+$/) exit 1; for(i=1;i<=4;i++) if($i>255) exit 1; if($5<16 || $5>30) exit 1; if(!($1==10 || ($1==172 && $2>=16 && $2<=31) || ($1==192 && $2==168))) exit 1}'
}
owned() { test -d "$runtime" && test ! -L "$runtime" && test -f "$runtime/owned"; }
is_mounted() { awk -v p="${1:-$resolver}" '$2==p {ok=1} END {exit !ok}' /proc/mounts; }
rollback() {
    owned || return 0
    subnet=$(cat "$runtime/subnet")
    valid_subnet "$subnet" || return 1
    if test -f "$runtime/rule-requested"; then
        ip rule del pref "$priority" table "$table" 2>/dev/null || :
    fi
    # Delete only exact routes we requested; never flush another owner's table.
    if test -f "$runtime/table-requested"; then
        if test "$(cat "$runtime/policy-version" 2>/dev/null || :)" = 2; then
            for destination in $destinations; do
                ip route del throw "$destination" table "$table" 2>/dev/null || :
            done
        else
            # Recover an older trial using its original route forms.
            for destination in "$subnet" 224.0.0.0/24 239.255.255.250/32 255.255.255.255/32; do
                ip route del "$destination" dev wlan0 table "$table" 2>/dev/null || :
            done
        fi
        ip route del unreachable default table "$table" 2>/dev/null || :
        ip route flush cache || return 1
        # A failed delete must not be reported as restored or lose its journal.
        if ip rule show | grep -q "^$priority:"; then return 1; fi
        test -z "$(ip route show table "$table")" || return 1
    fi
    if test -f "$runtime/resolver-requested" && is_mounted; then
        cmp -s "$resolver" "$runtime/resolv.conf" || return 1
        umount "$resolver" || return 1
    fi
    if test -f "$runtime/dhcp-requested" && is_mounted "$dhcp_hook"; then
        shadow=$(cat "$runtime/dhcp-shadow")
        case "$shadow" in /tmp/eufy-dhcp-shadow.*) :;; *) return 1;; esac
        suffix=${shadow##*.}
        case "$suffix" in ''|*[!a-zA-Z0-9]*) return 1;; esac
        test ! -L "$shadow" && test -f "$shadow/script" || return 1
        cmp -s "$dhcp_hook" "$shadow/script" || return 1
        umount "$dhcp_hook" || return 1
    fi
    if test -f "$runtime/ipv6"; then
        # all/default first, then preserve each interface's original setting.
        while read -r name value; do
            case "$name:$value" in *[!a-zA-Z0-9_.:01-]*) return 1;; esac
            file=/proc/sys/net/ipv6/conf/$name/disable_ipv6
            test ! -f "$file" || printf '%s\n' "$value" > "$file" || return 1
        done < "$runtime/ipv6"
    fi
    rm -rf "$runtime"
}
unlock() {
    if test "$(cat "$lock/pid" 2>/dev/null || :)" = "$$"; then
        rm -f "$lock/pid"; rmdir "$lock" 2>/dev/null || :
    fi
}
if ! mkdir "$lock" 2>/dev/null; then
    oldpid=$(cat "$lock/pid" 2>/dev/null || :)
    case "$oldpid" in ''|*[!0-9]*) fail 'Network lock has no valid owner; inspect it.';; esac
    if kill -0 "$oldpid" 2>/dev/null; then fail 'Another network operation is active.'; fi
    rm "$lock/pid"; rmdir "$lock"
    mkdir "$lock" || fail 'Network lock changed.'
fi
printf '%s\n' "$$" > "$lock/pid"
trap unlock EXIT
trap 'exit 130' INT TERM HUP
# Never source saved settings as shell code.
test ! -L "$state" || fail 'Unsafe settings directory.'
mkdir -p "$state"; chmod 700 "$state"
write_setting() {
    key=$1; value=$2
    test ! -L "$state/$key" && test ! -L "$state/$key.new" || return 1
    printf '%s\n' "$value" > "$state/$key.new"
    mv "$state/$key.new" "$state/$key"
    sync
}
valid_seconds() {
    case "$1" in ''|*[!0-9]*) return 1;; esac
    test "$1" -ge 60 && test "$1" -le 600
}
case "$mode" in
online)
    rollback || fail 'Rollback incomplete; inspect routes and resolver before proceeding.'
    test ! -L "$state/network-boot-trial" || fail 'Unsafe boot trial request.'
    rm -f "$state/network-boot-trial"
    write_setting network-mode online
    echo 'online restored'; exit 0;;
expire)
    token=${2:-}
    if owned && test -f "$runtime/trial-token" && test "$(cat "$runtime/trial-token")" = "$token"; then
        rollback || fail 'Automatic rollback incomplete.'
        echo 'trial automatically restored online mode'
    fi
    exit 0;;
confirm)
    fail 'Persistent isolation is disabled after a reboot lockout; the bounded trial must expire.';;
arm-boot)
    subnet=${2:-}; seconds=${3:-}
    valid_subnet "$subnet" && valid_seconds "$seconds" && test "$seconds" -ge 180 || fail 'Boot trial requires a private subnet and 180..600 seconds.'
    test "$(cat /system/streaming-v1/network-boot-version 2>/dev/null || :)" = 1 || fail 'Installed firmware has no bounded boot-trial hook.'
    test ! -e "$runtime" && test ! -L "$runtime" || fail 'Restore online before arming a boot trial.'
    test ! -e "$state/network-boot-trial" || fail 'A boot trial is already armed; restore online to cancel it.'
    boot_id=$(cat /proc/sys/kernel/random/boot_id)
    write_setting network-boot-trial "$subnet $seconds $boot_id"
    echo 'One boot trial armed. No routes changed; no reboot requested.'; exit 0;;
boot)
    # Old persistent settings never acquire new meaning. The separate request
    # below is one-shot and must have been armed on a different kernel boot.
    configured=$(cat "$state/network-mode" 2>/dev/null || echo online)
    if test "$configured" != online; then
        write_setting network-mode online
        echo 'Saved isolation retired: this firmware starts online; persistence is disabled.'
    fi
    test ! -L "$state/network-boot-trial" || fail 'Unsafe boot trial request.'
    test -f "$state/network-boot-trial" || exit 0
    read -r subnet seconds armed_boot extra < "$state/network-boot-trial" || fail 'Malformed boot trial request.'
    valid_subnet "$subnet" && valid_seconds "$seconds" && test "$seconds" -ge 180 && test -z "$extra" || fail 'Invalid boot trial request.'
    boot_id=$(cat /proc/sys/kernel/random/boot_id)
    test -n "$armed_boot" && test "$armed_boot" != "$boot_id" || exit 0
    # Consume durably before any network operation. A reboot after a failed
    # attempt therefore starts online, even if its expiry timer never ran.
    test ! -L "$state/network-boot-consumed" || fail 'Unsafe boot trial receipt.'
    mv "$state/network-boot-trial" "$state/network-boot-consumed"
    sync
    if test ! -e "$resolver" && test ! -L "$resolver"; then
        : > "$resolver"
    fi
    ;;
trial)
    subnet=${2:-}; seconds=${3:-}
    valid_seconds "$seconds" || fail 'Trial must be 60..600 seconds.';;
*) fail 'Usage: network.sh trial|arm-boot SUBNET SECONDS | online | confirm | boot';;
esac
valid_subnet "$subnet" || fail 'Invalid private subnet.'
# PID reuse within one boot must not let an older expiry timer match a newer
# trial. The kernel supplies a fresh identifier for every policy application.
token=$(cat /proc/sys/kernel/random/uuid)
test "${#token}" -eq 36 || fail 'Trial identifier unavailable; no network policy applied.'
printf '%s\n' "$token" | grep -Eq '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$' || fail 'Trial identifier unavailable; no network policy applied.'
test ! -e "$runtime" && test ! -L "$runtime" || fail 'Existing network trial/policy; restore online first.'
ip route get 127.0.0.1 >/dev/null || fail 'Routing lookup is unavailable.'
test -z "$(ip route show table "$table")" || fail 'Routing table is already in use.'
# No earlier policy may bypass our terminal unreachable route (except local).
ip rule show | awk -F : -v n="$priority" '$1+0==0 && $2 !~ /^[ \t]*from all lookup local[ \t]*$/ {bad=1} $1+0>0 && $1+0<=n {bad=1} END {exit bad}' || fail 'Conflicting routing rules.'
test -f "$resolver" && test ! -L "$resolver" || fail 'Unexpected resolver path.' 
! is_mounted || fail 'Resolver already has a mount.'
test -f "$dhcp_hook" && test ! -L "$dhcp_hook" || fail 'Unexpected DHCP hook.'
! is_mounted "$dhcp_hook" || fail 'DHCP hook already has a mount.'
test "$(md5sum "$dhcp_hook" | awk '{print $1}')" = a881925139729153a82420a80a6b763f || fail 'Unreviewed DHCP hook; no policy applied.'
test -w /proc/sys/net/ipv6/conf/all/disable_ipv6 && test -w /proc/sys/net/ipv6/conf/default/disable_ipv6 || fail 'Cannot disable IPv6; refusing incomplete isolation.'
mkdir "$runtime"; touch "$runtime/owned"
printf '%s\n' "$subnet" > "$runtime/subnet"
printf '2\n' > "$runtime/policy-version"
# Save all/default first to make rollback deterministic.
for name in all default; do
    printf '%s %s\n' "$name" "$(cat /proc/sys/net/ipv6/conf/$name/disable_ipv6)" >> "$runtime/ipv6"
done
for file in /proc/sys/net/ipv6/conf/*/disable_ipv6; do
    name=${file%/disable_ipv6}; name=${name##*/}
    case "$name" in all|default) continue;; esac
    printf '%s %s\n' "$name" "$(cat "$file")" >> "$runtime/ipv6"
done
# Failure at any later step rolls back this transaction.
trap 'rollback || :; unlock' EXIT
if test "$seconds" -gt 0; then
    printf '%s\n' "$token" > "$runtime/trial-token"
    helper=$0
    # Survive SSH disconnection. Expiry uses the token, so an old timer cannot
    # undo a newer trial. Retry briefly if another operation holds the lock.
    (trap '' HUP; trap - EXIT; sleep "$seconds"; count=0
     while test "$count" -lt 10; do
         sh "$helper" expire "$token" && exit 0
         count=$((count+1)); sleep 2
     done) </dev/null > /tmp/eufy-network-rollback.log 2>&1 &
fi
# The ordinary resolver stays writable through this hard link while its normal
# pathname is covered by a read-only DNS sink. Only the reviewed DHCP script is
# redirected; address, route and hook behaviour remain stock. After unmounting,
# the normal path therefore exposes current lease settings, not a stale copy.
# Keep the tiny shadow directory until reboot: an in-flight DHCP invocation may
# still be opening its alias after rollback. It refers to the same backing inode.
shadow=$(mktemp -d /tmp/eufy-dhcp-shadow.XXXXXX)
chmod 700 "$shadow"
ln "$resolver" "$shadow/resolv.conf"
awk -v path="$shadow/resolv.conf" '
    $0 == "RESOLV_CONF=\"/etc/resolv.conf\"" { count++; print "RESOLV_CONF=\"" path "\""; next }
    { print }
    END { if(count!=1) exit 1 }
' "$dhcp_hook" > "$shadow/script"
chmod 700 "$shadow/script"
printf '%s\n' "$shadow" > "$runtime/dhcp-shadow"
touch "$runtime/dhcp-requested"
mount -o bind "$shadow/script" "$dhcp_hook"
mount -o remount,bind,ro "$shadow/script" "$dhcp_hook"
printf 'nameserver 127.0.0.1\noptions attempts:1 timeout:1\n' > "$runtime/resolv.conf"
touch "$runtime/resolver-requested"
mount -o bind "$runtime/resolv.conf" "$resolver"
mount -o remount,bind,ro "$runtime/resolv.conf" "$resolver"
printf '1\n' > /proc/sys/net/ipv6/conf/default/disable_ipv6
printf '1\n' > /proc/sys/net/ipv6/conf/all/disable_ipv6
touch "$runtime/table-requested"
ip route add unreachable default table "$table"
for destination in $destinations; do
    ip route add throw "$destination" table "$table"
done
touch "$runtime/rule-requested"
ip rule add pref "$priority" table "$table"
ip route flush cache
# Kernel routes, not a polling loop, enforce the default deny.
if ip route get 1.1.1.1 >/dev/null 2>&1; then fail 'Public route remains reachable.'; fi
if ip route get 8.8.8.8 >/dev/null 2>&1; then fail 'Public DNS route remains reachable.'; fi
test "$(cat /proc/sys/net/ipv6/conf/all/disable_ipv6)" = 1
cmp -s "$resolver" "$runtime/resolv.conf"
touch "$runtime/ready"
trap unlock EXIT
echo "local-only active; IPv4 private LAN routes preserved; IPv6 disabled; standard DNS disabled; rollback_seconds=$seconds"
