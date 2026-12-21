"""HomeKit Talk setting, read by the boot gate at every start-up.

The gate raises the HomeKit configuration number once whenever the Speaker
appears or goes, so Home shows or hides Talk after the next normal reboot.
A one-boot trial armed by hand still takes precedence for its boot.
"""
import json
from common import Stop, require

STATE='/data/eufy-streaming'
SETTING=STATE+'/homekit-talk'
PUBLISHED=STATE+'/homekit-talk-published'
TRIAL=STATE+'/homekit-talk-trial'
VERSION='/system/streaming-v1/talk-version'
REPORT='/tmp/eufy-homekit-talk.json'
RECORDING=STATE+'/recording-mode'
MODE='play24-v1'
RUNNING={0:'off',1:'count trial',2:'on, 16 kHz trial',3:'on'}

# The camera's shell has no head; dd bounds each read.
STATUS=f'''r() {{ dd if="$1" bs="$2" count=1 2>/dev/null | sed -n 1p; }}
printf 'version='; r {VERSION} 8; echo
printf 'saved='; if test -L {SETTING}; then echo invalid; elif test -f {SETTING}; then r {SETTING} 16; echo; else echo absent; fi
printf 'home='; if test -f {PUBLISHED} && test ! -L {PUBLISHED}; then r {PUBLISHED} 8; echo; else echo absent; fi
printf 'trial='; if test -e {TRIAL} || test -L {TRIAL}; then echo armed; else echo none; fi
printf 'running='; if test -f {REPORT}; then r {REPORT} 512; echo; else echo absent; fi
printf 'recording='; if test -L {RECORDING}; then echo invalid; elif test ! -e {RECORDING}; then echo native
elif test -f {RECORDING} && test "$(wc -c < {RECORDING})" -le 16; then v=$(cat {RECORDING}); case "$v" in native|plain) echo "$v";; *) echo invalid;; esac
else echo invalid; fi
'''

def parse(text):
    """The status script's lines; unexpected values read as unknown, never as on."""
    values={}
    for line in text.splitlines():
        key,sep,value=line.partition('=')
        if sep and key in ('version','saved','home','trial','running','recording') and key not in values:values[key]=value.strip()
    require(len(values)==6,'Unexpected Talk status reply.')
    saved={'absent':'off',MODE:'on'}.get(values['saved'],'invalid')
    home={'on':'on','off':'off'}.get(values['home'])
    running,counters='off',None
    if values['running']!='absent':
        try:report=json.loads(values['running'])
        except ValueError:report=None
        if isinstance(report,dict) and report.get('mode') in RUNNING:
            running=RUNNING[report['mode']]
            counters={k:report[k] for k in ('payloads','played','decoded','errors') if isinstance(report.get(k),int)}
        else:running='unknown'
    return {'supported':values['version']=='1','saved':saved,'home':home,'trial_armed':values['trial']=='armed',
            'running':running,'counters':counters,
            # The start-up gate runs Talk only with plain recording; native exits before it reads the setting.
            # The status script applies the gate's own checks to the saved format.
            'recording':values['recording'] if values['recording'] in ('native','plain') else 'unknown'}

def status(target,ssh):
    result=parse(ssh(target,STATUS))
    running_on=result['running'] in ('on','on, 16 kHz trial','count trial')
    return {'camera_changes':False,**result,'saved_matches_runtime':(result['saved']=='on')==running_on and result['running']!='unknown'}

def configure(target,action,ssh,*,apply=False):
    require(action in ('status','on','off'),'Unknown Talk action.')
    require(action!='status' or not apply,'Choose on or off to change Talk.')
    current=status(target,ssh)
    if action=='status':return current
    require(current['supported'],'This firmware has no Talk setting. Update the camera first; nothing was changed.')
    plan={'action':action,'talk':action,'saved_before':current['saved'],'camera_changes':False,
          'effective':'next normal reboot','reboot_required':True}
    if action=='on' and current['recording']!='plain':plan.update(needs_plain_recording=True,recording=current['recording'])
    if current['saved']==action:return {**plan,'already_saved':True,'reboot_required':False}
    if not apply:return plan
    require(ssh(target,'cat /userdata/user_info/ota_label',binary=True)==bytes(4),
            'An update is pending or unrecognized; the Talk setting was not changed.')
    if action=='on':
        ssh(target,f'set -e; umask 077; test -d {STATE}; test ! -L {STATE}; rm -f {SETTING}; '
                   f'printf "{MODE}\\n" > {STATE}/.homekit-talk.new; mv {STATE}/.homekit-talk.new {SETTING}; sync')
    else:
        ssh(target,f'set -e; test -d {STATE}; rm -f {SETTING}; sync')
    after=status(target,ssh)
    if after['saved']!=action:raise Stop('The Talk setting did not read back as saved; check it with: ./eufyctl talk CAMERA')
    return {**plan,'camera_changes':True,'saved_and_readback_verified':True}
