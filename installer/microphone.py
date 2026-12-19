"""Microphone level: the volume that Eufy's HomeKit code stores and applies at every start.

It is one byte in the program's HomeKit store, next to the pairing keys. Entries are 136 bytes:
used, domain, key, length, data. Domain 0, key 0 holds four bytes: microphone muted, microphone
volume, speaker muted, speaker volume. Only entry headers and those four bytes leave the camera.
"""
import re
import struct
from common import Stop, require

STORE='/userdata/user_info/FlashKeyValueStore.dat'
ENTRY=136
STATE='01000004' # Used, domain 0, key 0, four bytes.
LEVEL=0xb38120 # What the vendor program gave its audio library.
DEFAULT=100 # The program's own choice while nothing is stored.

READ=f'''set -eu
f={STORE}
word() {{ dd if="$1" bs=4 skip="$2" count=1 2>/dev/null | hexdump -v -e '1/1 "%02x"'; }}
p=$(pidof home_security)
case "$p" in ''|*[!0-9]*) exit 1;; esac
test "$(readlink /proc/$p/exe)" = /system/bin/home_security
echo "running $(word /proc/$p/mem {LEVEL//4})"
if test ! -e "$f" && test ! -L "$f"; then exit 0; fi
test -f "$f" && test ! -L "$f"
size=$(wc -c < "$f")
echo "size $size"
test $((size%{ENTRY})) -eq 0 && test "$size" -le {100*ENTRY} || exit 0
i=0
while test $((i*{ENTRY})) -lt "$size"; do
 head=$(word "$f" $((i*{ENTRY//4})))
 echo "entry $head"
 if test "$head" = {STATE}; then echo "state $i $(word "$f" $((i*{ENTRY//4}+1)))"; fi
 i=$((i+1))
done
'''

def parse(text):
    """The saved volume and where it is; anything but one plain state entry is refused later."""
    rows=[line.split() for line in text.splitlines()]
    running=[r[1] for r in rows if len(r)==2 and r[0]=='running']
    require(len(running)==1 and re.fullmatch('[0-9a-f]{8}',running[0]),'The microphone level is unreadable.')
    level=struct.unpack('<i',bytes.fromhex(running[0]))[0]
    require(0<=level<=100,'Unexpected microphone level.')
    size=[int(r[1]) for r in rows if len(r)==2 and r[0]=='size' and r[1].isdigit()]
    entries=[r[1] for r in rows if len(r)==2 and r[0]=='entry']
    states=[(int(r[1]),bytes.fromhex(r[2])) for r in rows
            if len(r)==3 and r[0]=='state' and r[1].isdigit() and re.fullmatch('[0-9a-f]{8}',r[2])]
    result={'running':level,'saved':None,'muted':None,'index':None,'state':None,'store':'absent'}
    if not size:return result
    known=(entries and len(entries)*ENTRY==size[0] and all(e.startswith('01') and int(e[6:],16)<=ENTRY-4 for e in entries)
           and len(states)==entries.count(STATE)<=1)
    result['store']='recognized' if known else 'unrecognized'
    if known and states:
        index,state=states[0]
        if state[0] in (0,1) and state[2] in (0,1) and state[1]<=100 and state[3]<=100:
            result.update(saved=state[1],muted=bool(state[0]),index=index,state=state.hex())
        else:result['store']='unrecognized'
    return result

def public(result):
    return {'running':result['running'],'saved':result['saved'],'muted':result['muted'],'store':result['store']}

def status(target,ssh):
    return {'camera_changes':False,**public(parse(ssh(target,READ)))}

def write_script(index,state,level):
    """Change one byte of a copy, and replace the store only if the program has not rewritten it since."""
    old,new=bytes.fromhex(state),bytearray(bytes.fromhex(state));new[1]=level
    word=index*(ENTRY//4)+1;new_file=STORE.rsplit('/',1)[0]+'/.microphone.new'
    return f'''set -eu
umask 077
f={STORE}; n={new_file}
word() {{ dd if="$1" bs=4 skip={word} count=1 2>/dev/null | hexdump -v -e '1/1 "%02x"'; }}
sum() {{ md5sum < "$1"; }}
test -f "$f" && test ! -L "$f"
rm -f "$n"; trap 'rm -f "$n"' EXIT
before=$(sum "$f")
cp -p "$f" "$n"
test "$(sum "$n")" = "$before"
test "$(word "$n")" = {old.hex()}
printf '\\{level:03o}' | dd of="$n" bs=1 seek={word*4+1} conv=notrunc 2>/dev/null
test "$(word "$n")" = {bytes(new).hex()}
test "$(wc -c < "$n")" = "$(wc -c < "$f")"
sync
test "$(sum "$f")" = "$before"
mv "$n" "$f"
sync
'''

def configure(target,ssh,level=None,*,apply=False):
    if level is None:
        require(not apply,'Give a level from 0 to 100 to change it.')
        return status(target,ssh)
    require(re.fullmatch('[0-9]{1,3}',level) and int(level)<=100,'Give a level from 0 to 100.')
    level=int(level);current=parse(ssh(target,READ))
    require(current['store']!='unrecognized','The HomeKit store of this camera looks different from the one this command knows. Nothing was changed.')
    require(current['saved'] is not None,f"Eufy's HomeKit code has stored no volume on this camera, so it starts at {DEFAULT}, the most there is. Nothing was changed.")
    plan={'level':level,**public(current),'camera_changes':False,'effective':'next normal reboot','reboot_required':True}
    if current['saved']==level:return {**plan,'already_saved':True,'reboot_required':current['running']!=level}
    if not apply:return plan
    require(ssh(target,'cat /userdata/user_info/ota_label',binary=True)==bytes(4),
            'An update is pending or unrecognized; the microphone level was not changed.')
    ssh(target,write_script(current['index'],current['state'],level))
    after=status(target,ssh)
    if after['saved']!=level:raise Stop('The microphone level did not read back as saved; check it with: ./eufyctl mic CAMERA')
    return {**plan,**after,'camera_changes':True,'saved_and_readback_verified':True}

def render(result,camera):
    reboot='./eufyctl reboot '+camera+' --apply';now=f'{result["running"]} of 100'
    if 'level' not in result:
        lines=[f'{camera} — microphone level: {now}']
        if result['muted']:lines.append('Muted in HomeKit.')
        if result['store']=='unrecognized':lines.append('The stored volume is not readable on this camera.')
        elif result['saved'] is None:lines.append(f"No volume is stored, so Eufy's HomeKit code starts at {DEFAULT}.")
        elif result['saved']!=result['running']:lines.append(f'Stored for the next start: {result["saved"]}. Apply with: {reboot}')
        else:lines.append(f'Change it with: ./eufyctl mic {camera} 80 --apply')
        return '\n'.join(lines)
    if result.get('already_saved'):
        return f'The microphone level is already {result["level"]}.' if not result['reboot_required'] else f'{result["level"]} is already stored. Apply with: {reboot}'
    if result['camera_changes']:
        return (f'Stored microphone level {result["level"]} (now {now}). Apply with: {reboot}\n'
                'Reboot soon: until then a change to the pairing in Home can put the old level back.')
    return f'Set the microphone level to {result["level"]} from the next reboot (now {now}). It applies to Home, RTSP and SD recordings. Add --apply to save.'
