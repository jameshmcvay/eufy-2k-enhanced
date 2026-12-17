"""Microphone level for everything the camera sends and records. Needs the pan and tilt package."""
import struct
import time
from common import require,Stop
from ptz import KEPT,RUNTIME

SETTING=KEPT+'/microphone'
LEVEL=0xb38120 # What the vendor program gave its audio library.
HOME=0x10b27dc # HomeKit's own value is the last byte of this word.
LEVELS=range(0,101)


def running(target,ssh):
    raw=ssh(target,'set -e; p=$(pidof home_security); case "$p" in ""|*[!0-9]*) exit 1;; esac; '
                   'test "$(readlink /proc/$p/exe)" = /system/bin/home_security; '+
                   '; '.join(f'dd if=/proc/$p/mem bs=4 skip={a//4} count=1 2>/dev/null' for a in (LEVEL,HOME)),binary=True)
    require(len(raw)==8,'The microphone level is unreadable.')
    level,home=struct.unpack('<iI',raw);home>>=24
    require(0<=level<=120 and home<=100,'Unexpected microphone level.')
    return level,home


def status(target,ssh):
    text=ssh(target,f'cat {SETTING} 2>/dev/null || :; echo; test ! -e {RUNTIME}/ptz-control.so || echo module').split()
    saved=int(text[0]) if text and text[0].isdigit() and int(text[0]) in LEVELS else None
    level,home=running(target,ssh)
    return {'camera_changes':False,'saved':saved,'running':level,'homekit':home,'supported':'module' in text}


def configure(target,ssh,level=None,apply=False):
    require(target['model']=='T8410P','The microphone level needs the pan and tilt package, so only the T8410P has it. Nothing changed.')
    current=status(target,ssh)
    if level is None:
        require(not apply,'Give a level from 0 to 100, or default.');return current
    require(level=='default' or level.isdigit() and int(level) in LEVELS,'Give a level from 0 to 100, or default.')
    wanted=None if level=='default' else int(level)
    require(current['supported'],'The microphone level needs the pan and tilt package. Install it with: ptz CAMERA enable --apply, then reboot.')
    plan={**current,'wanted':wanted}
    if not apply:return plan
    ssh(target,f'set -eu; umask 077; test -d {KEPT}; test ! -L {KEPT}; '+
        (f'rm -f {SETTING}' if wanted is None else f'echo {wanted} > {SETTING}.new; mv {SETTING}.new {SETTING}')+'; sync')
    # The module reads the file every few seconds.
    goal=current['homekit'] if wanted is None else wanted
    for _ in range(12):
        after=status(target,ssh)
        if after['running']==goal:return {**after,'wanted':wanted,'camera_changes':True}
        time.sleep(1)
    raise Stop('The level is saved, but the camera has not taken it. If the pan and tilt package is older than this toolkit, update it with: ptz CAMERA enable --apply, then reboot.')


def render(result,camera,apply):
    me='./eufyctl mic '+camera
    if 'wanted' in result and not apply:
        return 'Set the microphone level '+('back to HomeKit\'s own' if result['wanted'] is None else 'to '+str(result['wanted']))+f' (now {result["running"]}). Add --apply to do it.'
    text=f'Microphone level: {result["running"]} of 100'+('' if result['saved'] is not None else ", HomeKit's own setting")
    if result['camera_changes']:return text+'\nIt applies at once to Home, RTSP and SD recordings, and after every restart.'
    return text+(f'\nBack to HomeKit\'s own ({result["homekit"]}) with: {me} default --apply' if result['saved'] is not None else f'\nChange it with: {me} 80 --apply')
