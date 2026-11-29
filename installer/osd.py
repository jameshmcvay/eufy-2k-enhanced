"""Timestamp overlay setting in both vendor INI copies, with readback.

The vendor program reads the setting once at start-up, so a change takes
effect on the next normal reboot. Runtime addresses are for the 2.3.2.6
program. HomeKit pairing or removal and a factory reset overwrite the choice.
"""
import hashlib
import json
import re
import secrets
import struct
from common import Stop, require

PRIMARY='/userdata/user_info/info.ini'
BACKUP='/userdatabak/user_info/info_bak.ini'
LOCK='/userdata/user_info/.eufy-osd-lock'
OTHER_LOCKS=('/userdata/user_info/.eufy-rtsp-config-lock','/userdata/user_info/.eufy-motion-lock')
MODES={b'0':'timestamp',b'1':'timestamp-and-logo',b'2':'off'}
RUNTIME=0xb36d04
GUARD=0x6142bc
GUARD_WORDS=struct.pack('<3I',0x3c0200b3,0x8fc30028,0xac436d04)
LINE=re.compile(rb'([ \t]*water_mark[ \t]*=[ \t]*)(\S*)([ \t]*\r?\n?)')

def row(data):
    """The one overlay line inside [indoorusrinfo], as (line index, match)."""
    require(isinstance(data,bytes) and 0<len(data)<=65536 and b'\x00' not in data,'Invalid native settings file.')
    found=[];sections=0;inside=False
    for index,line in enumerate(data.splitlines(keepends=True)):
        section=re.match(rb'\s*\[([^]]+)\]',line)
        if section:
            inside=section[1].strip()==b'indoorusrinfo';sections+=inside
        elif inside and LINE.fullmatch(line):found.append((index,LINE.fullmatch(line)))
    require(sections==1 and len(found)==1 and found[0][1][2] in MODES,
            'Overlay setting is missing, repeated or unrecognized; no changes made.')
    return found[0]

def saved(data):return row(data)[1][2]

def update(data,value):
    """Replace the one value, retaining every other byte."""
    require(value in MODES,'Unsupported overlay setting.')
    index,match=row(data)
    lines=data.splitlines(keepends=True)
    lines[index]=match[1]+value+match[3]
    out=b''.join(lines)
    require(saved(out)==value and len(out)==len(data),'Overlay setting did not round-trip.')
    return out

def read(target,ssh,path):
    return ssh(target,'set -e; test -f '+path+'; test ! -L '+path+'; cat '+path,binary=True)

def runtime(target,ssh):
    script=('set -e; p=$(pidof home_security); case "$p" in ""|*[!0-9]*) exit 1;; esac; '
            'test "$(readlink /proc/$p/exe)" = /system/bin/home_security; '
            f'dd if=/proc/$p/mem bs=4 skip={GUARD//4} count=3 2>/dev/null; '
            f'dd if=/proc/$p/mem bs=4 skip={RUNTIME//4} count=1 2>/dev/null')
    raw=ssh(target,script,binary=True)
    require(len(raw)==16 and raw[:12]==GUARD_WORDS,'Native overlay layout changed; running mode unavailable.')
    # The vendor program draws any value other than 0 and 2 as timestamp and logo.
    return MODES.get(b'%d'%struct.unpack('<i',raw[12:])[0],'timestamp-and-logo')

def status(target,ssh):
    copies=[MODES[saved(read(target,ssh,path))] for path in (PRIMARY,BACKUP)]
    try:running=runtime(target,ssh)
    except Stop:running=None
    return {'camera_changes':False,'saved':copies[0],'backup_copy':copies[1],'running':running,
            'runtime_verified':running is not None,'saved_matches_runtime':running==copies[0],
            'unfinished_transaction':ssh(target,'if test -e '+LOCK+' || test -L '+LOCK+'; then echo yes; else echo no; fi').strip()=='yes'}

def recover(target,ssh,apply=False):
    if not apply:return {'action':'recover','camera_changes':False,'reboot_required':False}
    raw=ssh(target,'if test -f '+LOCK+'/transaction.json; then cat '+LOCK+'/transaction.json; else echo no-journal; fi')
    if raw.strip()=='no-journal':
        # No destination is written before the journal is published.
        ssh(target,'set -e; test ! -L '+LOCK+'; if test -d '+LOCK+'; then rm -f '+LOCK+'/transaction.json.new; rmdir '+LOCK+'; fi')
        return {'action':'recover','camera_changes':True,'transaction_lock_cleared':True,'settings_restoration_claimed':False}
    try:record=json.loads(raw)
    except (ValueError,TypeError):raise Stop('Invalid overlay transaction journal; no recovery changes made.') from None
    stage=record.get('stage','') if isinstance(record,dict) else ''
    require(isinstance(stage,str) and re.fullmatch(r'/userdata/user_info/\.eufy-osd-[0-9a-f]{24}',stage),'Invalid overlay transaction path.')
    for key in ('original','updated'):
        require(isinstance(record.get(key),list) and len(record[key])==2 and
                all(isinstance(h,str) and re.fullmatch(r'[0-9a-f]{32}',h) for h in record[key]),'Invalid overlay transaction hashes.')
    # Compare every destination before restoring any. Refuse concurrent changes.
    script='set -e; test ! -L '+stage+'; '
    for i,path in enumerate((PRIMARY,BACKUP)):
        script+='test -f '+path+'; test ! -L '+path+'; h=$(md5sum '+path+' | awk \'{print $1}\'); '
        script+='test "$h" = '+record['original'][i]+' -o "$h" = '+record['updated'][i]+'; '
        script+='if test "$h" != '+record['original'][i]+'; then test -f '+stage+'/old'+str(i)+'; '
        script+='test ! -L '+stage+'/old'+str(i)+'; test "$(md5sum '+stage+'/old'+str(i)+' | awk \'{print $1}\')" = '+record['original'][i]+'; fi; '
    for i,path in enumerate((PRIMARY,BACKUP)):
        script+='h=$(md5sum '+path+' | awk \'{print $1}\'); '
        script+='if test "$h" != '+record['original'][i]+'; then test "$h" = '+record['updated'][i]+'; cp -p '+stage+'/old'+str(i)+' '+path+'; fi; '
    script+='sync'
    ssh(target,script)
    for i,path in enumerate((PRIMARY,BACKUP)):
        require(hashlib.md5(read(target,ssh,path)).hexdigest()==record['original'][i],'Overlay recovery readback failed.')
    ssh(target,'set -e; if test -d '+stage+'; then rm -f '+stage+'/new0 '+stage+'/new1 '+stage+'/old0 '+stage+'/old1; rmdir '+stage+'; fi; rm '+LOCK+'/transaction.json; rmdir '+LOCK)
    return {'action':'recover','camera_changes':True,'original_settings_restored':True,'reboot_required':False}

def configure(target,action,ssh,*,apply=False,logo=False):
    require(action in ('status','on','off','recover'),'Unknown overlay action.')
    require(not logo or action=='on','The logo option applies only to on.')
    require(action!='status' or not apply,'Choose on or off to change the overlay.')
    if action=='status':return status(target,ssh)
    if action=='recover':return recover(target,ssh,apply)
    value=b'2' if action=='off' else b'1' if logo else b'0'
    originals=[read(target,ssh,path) for path in (PRIMARY,BACKUP)]
    updated=[update(data,value) for data in originals]
    plan={'action':action,'overlay':MODES[value],'saved_before':MODES[saved(originals[0])],'camera_changes':False,
          'effective':'next normal reboot','reboot_required':True}
    if updated==originals:return {**plan,'already_saved':True,'reboot_required':False}
    if not apply:return plan
    require(ssh(target,'cat /userdata/user_info/ota_label',binary=True)==bytes(4),
            'An update is pending or unrecognized; the overlay setting was not changed.')
    busy=ssh(target,'for p in '+' '.join(OTHER_LOCKS+(LOCK,))+'; do if test -e $p || test -L $p; then echo busy; fi; done')
    require(busy.strip()=='','Another settings change is unfinished; the overlay setting was not changed.')
    hashes=[hashlib.md5(data).hexdigest() for data in originals]
    stage='/userdata/user_info/.eufy-osd-'+secrets.token_hex(12)
    journal={'stage':stage,'original':hashes,'updated':[hashlib.md5(data).hexdigest() for data in updated]}
    ssh(target,'set -e; umask 077; test ! -e '+stage+'; test ! -L '+stage+'; test ! -L '+LOCK+'; mkdir '+LOCK+'; '
        'cat > '+LOCK+'/transaction.json.new; sync; mv '+LOCK+'/transaction.json.new '+LOCK+'/transaction.json; sync; mkdir '+stage,
        input=json.dumps(journal).encode())
    committed=False
    try:
        for i,(path,data) in enumerate(zip((PRIMARY,BACKUP),updated)):
            new=stage+'/new'+str(i)
            # Copy first so the replacement keeps the original's mode and owner.
            ssh(target,'set -e; cp -p '+path+' '+new+'; cat > '+new,input=data)
            require(ssh(target,'cat '+new,binary=True)==data,'Staged overlay settings failed readback.')
        script='set -e; '
        for i,path in enumerate((PRIMARY,BACKUP)):
            script+='test -f '+path+'; test ! -L '+path+'; test "$(md5sum '+path+' | awk \'{print $1}\')" = '+hashes[i]+'; '
        script+='cp -p '+PRIMARY+' '+stage+'/old0; cp -p '+BACKUP+' '+stage+'/old1; sync; '
        script+='mv '+stage+'/new0 '+PRIMARY+'; '
        script+='if ! mv '+stage+'/new1 '+BACKUP+'; then cp -p '+stage+'/old0 '+PRIMARY+'; sync; exit 1; fi; sync'
        ssh(target,script)
        for path,data in zip((PRIMARY,BACKUP),updated):
            require(read(target,ssh,path)==data,'Overlay settings changed during verification; inspect before rebooting.')
        committed=True
    except Exception:
        try:recover(target,ssh,True)
        except Exception:raise Stop('Overlay change is unfinished. Run the osd recover action before retrying; do not reboot yet.') from None
        raise Stop('Overlay change did not complete; original settings were restored. No reboot requested.') from None
    finally:
        # Keep the originals on any uncertain result.
        if committed:ssh(target,'set -e; rm -f '+stage+'/old0 '+stage+'/old1; rmdir '+stage+'; rm '+LOCK+'/transaction.json; rmdir '+LOCK)
    return {**plan,'camera_changes':True,'saved_and_readback_verified':True}
