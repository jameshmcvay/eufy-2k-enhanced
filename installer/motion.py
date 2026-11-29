"""Local basic-motion configuration for the reviewed 2.3.2.4 binary.

The vendor stores a 171-byte structure, not an INI. Its native setter updates
several derived flags. Match those updates, preserve every other byte, and save
atomically for the next normal boot. Never inject calls into a running process.
"""
import hashlib
import struct
from common import Stop, require

PATH='/userdata/user_info/detection_settings'
LOCK='/userdata/user_info/.eufy-motion-lock'
SIZE=171
RUNTIME=0x1177198
SETTER_GUARD=0x551398

def decode(data):
    require(isinstance(data,bytes) and len(data)==SIZE,'Unsupported motion configuration size; no changes made.')
    require(data[0] in (0,1) and data[14] in (0,1) and data[16] in (0,1),
            'Unsupported motion flags; no changes made.')
    return data

def read(target,ssh,path=PATH):
    return decode(ssh(target,'set -e; test ! -L '+LOCK+'; test -f '+path+'; test ! -L '+path+'; '
                      'test "$(wc -c < '+path+')" -eq 171; cat '+path,binary=True))

def describe(data):
    return {'enabled':bool(data[0]),'detection_type':data[1],
            'tracking_enabled':bool(data[14]),'basic_detector_enabled':bool(data[22]),
            'ai_detector_enabled':bool(data[23])}

def update(data,enabled):
    # detection_settings_config_motion_detect_status at 0x551308;
    # type setter at 0x5514ac and tracking setter at 0x552d08.
    require(len(data)==SIZE and type(enabled) is bool,'Invalid motion request.')
    decode(data)
    require(1<=data[1]<=7,'This detection mode needs additional native review; no changes made.')
    out=bytearray(data);out[0]=int(enabled)
    if enabled:
        mode=data[1] | (2 if data[16] else 0)
        out[22]=int(bool(mode & 4));out[23]=int(bool(mode & 3))
        if mode & 3:out[45]={1:3,2:4,3:5}[mode & 3]
        out[24]=data[14]
    else:
        out[22]=out[24]=0
        out[23]=data[16]
        if data[16]:out[45]=4
    return bytes(out)

def runtime(target,ssh):
    script=('set -e; p=$(pidof home_security); case "$p" in ""|*[!0-9]*) exit 1;; esac; '
            'test "$(readlink /proc/$p/exe)" = /system/bin/home_security; '
            "start=$(awk '{print $22}' /proc/$p/stat); "
            f'dd if=/proc/$p/mem bs=1 skip={SETTER_GUARD} count=16 2>/dev/null; '
            f'dd if=/proc/$p/mem bs=1 skip={RUNTIME} count={SIZE} 2>/dev/null; '
            f'dd if=/proc/$p/mem bs=1 skip={RUNTIME} count={SIZE} 2>/dev/null; '
            "test \"$(awk '{print $22}' /proc/$p/stat)\" = \"$start\"")
    raw=ssh(target,script,binary=True)
    require(len(raw)==16+SIZE*2 and raw[:16]==struct.pack('<4I',0x8fc2002c,0x304300ff,0x3c020117,0xa0437198),
            'Native motion layout changed; runtime status unavailable.')
    require(raw[16:16+SIZE]==raw[16+SIZE:],'Motion changed during observation; retry status.')
    return decode(raw[16:16+SIZE])

def status(target,ssh):
    data=read(target,ssh);live=runtime(target,ssh)
    return {'camera_changes':False,'saved':describe(data),'runtime':describe(live),'runtime_verified':True,
            'saved_matches_runtime':data==live,
            'homekit_recording_requires_motion':True,
            'unfinished_transaction':ssh(target,'if test -e '+LOCK+'; then echo yes; else echo no; fi').strip()=='yes'}

def recover(target,ssh,apply):
    if not apply:return {'action':'recover','camera_changes':False}
    # Originals and staged bytes are retained until final readback succeeds.
    state=ssh(target,'test ! -L '+LOCK+'; if test -d '+LOCK+'; then echo present; else echo absent; fi').strip()
    if state=='absent':return {'action':'recover','camera_changes':False,'unfinished_transaction':False}
    expected=ssh(target,'test ! -L '+LOCK+'/expected; if test -f '+LOCK+'/expected; then cat '+LOCK+'/expected; fi').strip()
    if not expected:
        # No destination write occurs before a complete expected hash is synced.
        # Leave the current native file untouched, even if the first copy failed.
        cleanup(target,ssh)
        return {'action':'recover','original_settings_restored':False,'transaction_lock_cleared':True,'runtime_changed':False}
    old=read(target,ssh,LOCK+'/original')
    digest=hashlib.md5(old).hexdigest()
    require(len(expected)==32 and all(c in '0123456789abcdef' for c in expected),'Invalid motion recovery journal.')
    current=read(target,ssh)
    require(hashlib.md5(current).hexdigest() in (digest,expected),
            'Motion settings changed since this transaction; refusing to overwrite them.')
    ssh(target,'set -e; test ! -L '+LOCK+'; test ! -L '+PATH+'; '
        'h=$(md5sum '+PATH+' | awk \'{print $1}\'); test "$h" = '+digest+' -o "$h" = '+expected+'; '
        'cp '+LOCK+'/original '+LOCK+'/restore; chmod 600 '+LOCK+'/restore; mv '+LOCK+'/restore '+PATH+'; sync')
    require(read(target,ssh)==old,'Motion recovery readback failed.')
    cleanup(target,ssh)
    return {'action':'recover','original_settings_restored':True,'runtime_changed':False}

def cleanup(target,ssh):
    ssh(target,'set -e; rm -f '+LOCK+'/original '+LOCK+'/updated '+LOCK+'/expected '+LOCK+'/restore; rmdir '+LOCK)

def configure(target,action,ssh,apply=False):
    require(action in ('status','enable','disable','recover'),'Unknown motion action.')
    require(action!='status' or not apply,'Choose enable or disable to change motion detection.')
    if action=='status':return status(target,ssh)
    if action=='recover':return recover(target,ssh,apply)
    if apply:ssh(target,'test ! -e '+LOCK+' && test ! -L '+LOCK)
    original=read(target,ssh);new=update(original,action=='enable')
    plan={'action':action,'saved_before':describe(original),'saved_after':describe(new),
          'camera_changes':False,'effective':'next normal reboot','runtime_changed':False,
          'homekit_recording_requires_motion':True}
    if action=='disable':plan['warning']='Disabling motion can prevent new HomeKit recordings and motion events.'
    if not apply or new==original:return {**plan,'already_saved':new==original}
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,
            'An update is pending; motion settings were not changed.')
    oldhash=hashlib.md5(original).hexdigest();newhash=hashlib.md5(new).hexdigest()
    ssh(target,'set -e; umask 077; test ! -L '+LOCK+'; mkdir '+LOCK+'; '
        'cp '+PATH+' '+LOCK+'/original; chmod 600 '+LOCK+'/original')
    try:
        ssh(target,'set -e; cat > '+LOCK+'/updated; chmod 600 '+LOCK+'/updated',input=new)
        require(read(target,ssh,LOCK+'/original')==original and read(target,ssh,LOCK+'/updated')==new,
                'Staged motion settings failed readback.')
        ssh(target,'set -e; printf "%s" '+newhash+' > '+LOCK+'/expected; sync; '
            'test ! -L '+PATH+'; test "$(md5sum '+PATH+' | awk \'{print $1}\')" = '+oldhash+'; '
            'mv '+LOCK+'/updated '+PATH+'; sync')
        require(read(target,ssh)==new,'Motion settings changed during readback.')
    except Exception:
        raise Stop('Motion save is incomplete. Inspect motion status and use motion recover --apply before retrying; do not reboot yet.') from None
    cleanup(target,ssh)
    return {**plan,'camera_changes':True,'saved_and_readback_verified':True,'reboot_required':True}
