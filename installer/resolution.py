"""RTSP and SD recording resolution, read by the boot gate at every start-up.

1080p is the default. 2K is 2304x1296, the sensor's own size; the saved file
also holds its bitrate. HomeKit has its own encoder and setting (quality), and
2K fits in the camera's video memory only beside HomeKit at 1080p (balanced).
"""
import struct
from common import Stop, require

STATE='/data/eufy-streaming'
SETTING=STATE+'/rtsp-resolution'
VERSION='/system/streaming-v1/resolution-version'
DEFAULT_KBPS=2000
# The vendor's per-channel stream configs, 28 bytes each: width +0x28, height +0x2c, kbps +0x3c.
CONFIG_POINTER=0x1179bd8
# First word of the patched block in jz_stream_start: stock, or the 2K patch's.
PATCH_SITE=0x609fd8
PATCH_WORDS={0x0c153d75:'1080p',0x8fc20044:'2k'}

STATUS=f'''r() {{ dd if="$1" bs="$2" count=1 2>/dev/null | sed -n 1p; }}
printf 'version='; r {VERSION} 8; echo
printf 'saved='; if test -L {SETTING}; then echo invalid; elif test -f {SETTING}; then r {SETTING} 16; echo; else echo absent; fi
printf 'homekit='; if test -f {STATE}/quality; then r {STATE}/quality 16; echo; else echo default; fi
printf 'quality_version='; r /system/streaming-v1/quality-version 8; echo
'''


def size(value):
    """Width, height and kbps for a saved value: 1080p, or 2k-NNNN with 1000 to 2000 kbps in hundreds."""
    if value=='1080p':return 1920,1080,1000
    require(isinstance(value,str) and len(value)==7 and value[:3]=='2k-' and value[3:].isdigit(),'Unknown RTSP resolution.')
    kbps=int(value[3:])
    require(1000<=kbps<=2000 and kbps%100==0,'2K bitrate must be 1000 to 2000 kbps, in hundreds.')
    return 2304,1296,kbps


def saved(text):
    """Whether the firmware has the setting, the saved value, and HomeKit's saved quality."""
    values={}
    for line in text.splitlines():
        key,sep,value=line.partition('=')
        if sep and key in ('version','saved','homekit','quality_version') and key not in values:values[key]=value.strip()
    require(len(values)==4,'Unexpected resolution status reply.')
    value=values['saved']
    if value=='absent':value='1080p'
    else:
        try:size(value)
        except Stop:value='invalid'
    homekit=values['homekit']
    if homekit=='default':homekit='balanced' if values['quality_version']=='1' else 'detail'
    return values['version']=='1',value,homekit


def running(target,ssh):
    """What channel 0 runs now, from the vendor program's own config."""
    def words(address,count):
        raw=ssh(target,'set -e; p=$(pidof home_security); case "$p" in ""|*[!0-9]*) exit 1;; esac; '
                       'test "$(readlink /proc/$p/exe)" = /system/bin/home_security; '
                       f'dd if=/proc/$p/mem bs=4 skip={address//4} count={count} 2>/dev/null',binary=True)
        require(len(raw)==4*count,'Native stream configuration unreadable.')
        return struct.unpack('<%dI'%count,raw)
    patch=PATCH_WORDS.get(words(PATCH_SITE,1)[0])
    require(patch is not None,'Native resolution layout changed; running size unavailable.')
    pointer=words(CONFIG_POINTER,1)[0]
    require(0x400000<=pointer<0x40000000 and pointer%4==0,'Native stream configuration unreadable.')
    width,height=words(pointer+0x28,2);kbps=words(pointer+0x3c,1)[0]
    return {'width':width,'height':height,'kbps':kbps,'patched':patch=='2k'}


def status(target,ssh):
    supported,value,homekit=saved(ssh(target,STATUS))
    try:now=running(target,ssh)
    except Stop:now=None
    result={'camera_changes':False,'supported':supported,'saved':value,'running':now,'homekit_quality':homekit}
    if now and value!='invalid':
        width,height,kbps=size(value)
        result['saved_matches_runtime']=(now['width'],now['height'])==(width,height) and (value=='1080p' or now['kbps']==kbps)
    else:result['saved_matches_runtime']=False
    return result


def configure(target,action,ssh,*,apply=False,kbps=None,camera='CAMERA'):
    require(action in ('status','1080p','2k'),'Unknown resolution action.')
    require(action!='status' or not apply,'Choose 1080p or 2k to change the resolution.')
    require(kbps is None or action=='2k','A bitrate applies only to 2k.')
    current=status(target,ssh)
    if action=='status':return current
    require(current['supported'],'This firmware has no resolution setting. Update the camera first; nothing was changed.')
    require(action!='2k' or current['homekit_quality']=='balanced',
            f'2K fits in the camera\'s video memory only with HomeKit at 1080p. Run ./eufyctl quality {camera} balanced --apply first; nothing was changed.')
    value='1080p' if action=='1080p' else '2k-%04d'%(DEFAULT_KBPS if kbps is None else kbps)
    width,height,rate=size(value)
    plan={'action':action,'resolution':value,'width':width,'height':height,'kbps':rate,'saved_before':current['saved'],
          'homekit_quality':current['homekit_quality'],
          'camera_changes':False,'effective':'next normal reboot','reboot_required':True}
    if current['saved']==value:return {**plan,'already_saved':True,'reboot_required':False}
    if not apply:return plan
    require(ssh(target,'cat /userdata/user_info/ota_label',binary=True)==bytes(4),
            'An update is pending or unrecognized; the resolution was not changed.')
    if value=='1080p':ssh(target,f'set -e; test -d {STATE}; rm -f {SETTING}; sync')
    else:
        ssh(target,f'set -e; umask 077; test -d {STATE}; test ! -L {STATE}; rm -f {SETTING}; '
                   f'printf "{value}\\n" > {STATE}/.rtsp-resolution.new; mv {STATE}/.rtsp-resolution.new {SETTING}; sync')
    if saved(ssh(target,STATUS))[1]!=value:
        raise Stop('The resolution did not read back as saved; check it with: ./eufyctl resolution CAMERA')
    return {**plan,'camera_changes':True,'saved_and_readback_verified':True}
