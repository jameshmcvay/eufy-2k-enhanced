"""How Home may pair with the camera, read by the boot gate at every start-up.

Stock refuses Home's pairing while the camera is bound to a Eufy account,
unless the Eufy app has just opened its HomeKit window. Direct removes that
check, so Home pairs with the camera's own setup code and the Eufy app is not
needed. It changes nothing for a camera Home has already paired.
"""
import struct
from common import Stop, require

STATE='/data/eufy-streaming'
SETTING=STATE+'/homekit-pairing'
VERSION='/system/streaming-v1/pairing-version'
MODE='direct-v1'
# HAPPlatformKeyValueStoreEnumerate's branch past the check: stock, or patched.
PATCH_SITE=0x4ce49c
PATCH_WORDS={0x146200a8:'eufy',0x100000a8:'direct'}
# ghomekit_indoorcamera_info: bind type at +0x2da, the Eufy app's HomeKit window at +0x2e5.
INFO=0x12fc624
OWNER=0
MARKER_MD5='759add104a3604f12fa7783c1c2bd16b'  # md5 of MODE and a newline, compared whole
BOUND={0:'not bound',1:'Eufy account, not paired with Home',2:'paired with Home',3:'paired with Home'}

STATUS=f'''r() {{ dd if="$1" bs="$2" count=1 2>/dev/null | sed -n 1p; }}
printf 'version='; r {VERSION} 8; echo
printf 'saved='; if test -L {SETTING}; then echo invalid
elif test -f {SETTING}; then
 # As the launcher reads it: owned by root, no group or other access, exactly the mode and a newline.
 if ls -ln {SETTING} | awk '{{exit !(substr($1,1,1)=="-" && substr($1,5,6)=="------" && $3=="{OWNER}" && $5=="10")}}' && test "$(md5sum {SETTING} | awk '{{print $1}}')" = {MARKER_MD5}; then echo {MODE}; else echo invalid; fi
else echo absent; fi
'''


def validate(vendor):
    """The launcher's words, checked against the vendor program the image is built from."""
    import re
    from pathlib import Path
    text=(Path(__file__).resolve().parent/'assets/homekit_pairing_words.h').read_text()
    rows=[tuple(int(x,16) for x in r) for r in re.findall(r'\{(0x[0-9a-f]+),(0x[0-9a-f]+),(0x[0-9a-f]+)\}',text)]
    require(len(rows)==10,'Pairing patch table changed.')
    changed=[r for r in rows if r[1]!=r[2]]
    require(changed==[(PATCH_SITE,0x146200a8,0x100000a8)],'Pairing patch table changed.')
    for address,before,_ in rows:
        require(struct.unpack_from('<I',vendor,address-0x400000)[0]==before,'Vendor program does not match the pairing patch.')
    return rows


def saved(text):
    """Whether the firmware has the setting, and the saved value; odd values never read as direct."""
    values={}
    for line in text.splitlines():
        key,sep,value=line.partition('=')
        if sep and key in ('version','saved') and key not in values:values[key]=value.strip()
    require(len(values)==2,'Unexpected pairing status reply.')
    return values['version']=='1',{'absent':'eufy',MODE:'direct'}.get(values['saved'],'invalid')


def running(target,ssh):
    """What the vendor program runs now, and the camera's bind state, from its memory."""
    def words(address,count):
        raw=ssh(target,'set -e; p=$(pidof home_security); case "$p" in ""|*[!0-9]*) exit 1;; esac; '
                       'test "$(readlink /proc/$p/exe)" = /system/bin/home_security; '
                       f'dd if=/proc/$p/mem bs=4 skip={address//4} count={count} 2>/dev/null',binary=True)
        require(len(raw)==4*count,'Native pairing state unreadable.')
        return raw
    mode=PATCH_WORDS.get(struct.unpack('<I',words(PATCH_SITE,1))[0])
    require(mode is not None,'Native pairing layout changed; running mode unavailable.')
    first=(INFO+0x2da)&~3;info=words(first,4)
    bind=info[INFO+0x2da-first];window=info[INFO+0x2e5-first]
    return {'mode':mode,'bind_type':bind,'bound':BOUND.get(bind,'unknown'),'eufy_window_open':window==1}


def status(target,ssh):
    supported,value=saved(ssh(target,STATUS))
    try:now=running(target,ssh)
    except Stop:now=None
    return {'camera_changes':False,'supported':supported,'saved':value,'running':now,
            'saved_matches_runtime':bool(now) and now['mode']==value}


def configure(target,action,ssh,*,apply=False):
    require(action in ('status','direct','eufy'),'Unknown pairing action.')
    require(action!='status' or not apply,'Choose direct or eufy to change how Home pairs.')
    current=status(target,ssh)
    if action=='status':return current
    require(current['supported'],'This firmware has no pairing setting. Update the camera first; nothing was changed.')
    plan={'action':action,'pairing':action,'saved_before':current['saved'],'camera_changes':False,
          'effective':'next normal reboot','reboot_required':True}
    if current['saved']==action:
        # Unreadable running code proves nothing either way: read it again rather than reboot.
        return {**plan,'already_saved':True,'runtime_verified':current['running'] is not None,
                'reboot_required':not current['saved_matches_runtime'] if current['running'] else None}
    if not apply:return plan
    require(ssh(target,'cat /userdata/user_info/ota_label',binary=True)==bytes(4),
            'An update is pending or unrecognized; the pairing setting was not changed.')
    if action=='direct':
        ssh(target,f'set -e; umask 077; test -d {STATE}; test ! -L {STATE}; rm -f {SETTING}; '
                   f'printf "{MODE}\\n" > {STATE}/.homekit-pairing.new; mv {STATE}/.homekit-pairing.new {SETTING}; sync')
    else:
        ssh(target,f'set -e; test -d {STATE}; rm -f {SETTING}; sync')
    if saved(ssh(target,STATUS))[1]!=action:
        raise Stop('The pairing setting did not read back as saved; check it with: ./eufyctl pairing CAMERA')
    return {**plan,'camera_changes':True,'saved_and_readback_verified':True}
