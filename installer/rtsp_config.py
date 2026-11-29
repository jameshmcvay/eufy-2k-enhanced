"""Local NAS settings with preserved INIs, secret-free commands and readback.

Configuration takes effect on the next normal reboot. This module never kills
the camera application or an updater, and never writes a flash block device.
"""
import configparser
import hashlib
import json
import re
import secrets
import string
from common import Stop, require

PRIMARY='/userdata/user_info/record.ini'
BACKUP='/userdatabak/user_info/record.ini'
LOCK='/userdata/user_info/.eufy-rtsp-config-lock'

def recover(target,ssh,apply=False):
    if not apply:return {'action':'recover','camera_changes':False,'reboot_required':False}
    raw=ssh(target,'if test -f '+LOCK+'/transaction.json; then cat '+LOCK+'/transaction.json; else echo no-journal; fi')
    if raw.strip()=='no-journal':
        # Before journal publication no destination writes are possible. An
        # empty lock can also remain after successful cleanup; do not guess
        # which case occurred or claim to have restored settings here.
        ssh(target,'set -e; test ! -L '+LOCK+'; if test -d '+LOCK+'; then rm -f '+LOCK+'/transaction.json.new; rmdir '+LOCK+'; fi')
        return {'action':'recover','camera_changes':True,'transaction_lock_cleared':True,'settings_restoration_claimed':False}
    try:record=json.loads(raw)
    except (ValueError,TypeError):raise Stop('Invalid RTSP transaction journal; no recovery changes made.') from None
    stage=record.get('stage','')
    require(re.fullmatch(r'/userdata/user_info/\.eufy-rtsp-[0-9a-f]{24}',stage),'Invalid RTSP transaction path.')
    for key in ('original','updated'):
        require(isinstance(record.get(key),list) and len(record[key])==2 and
                all(isinstance(h,str) and re.fullmatch(r'[0-9a-f]{32}',h) for h in record[key]),'Invalid RTSP transaction hashes.')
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
        require(hashlib.md5(ssh(target,'cat '+path).encode()).hexdigest()==record['original'][i],'RTSP recovery readback failed.')
    ssh(target,'set -e; if test -d '+stage+'; then rm -f '+stage+'/new0 '+stage+'/new1 '+stage+'/old0 '+stage+'/old1; rmdir '+stage+'; fi; rm '+LOCK+'/transaction.json; rmdir '+LOCK)
    return {'action':'recover','camera_changes':True,'original_settings_restored':True,'reboot_required':False}

def parse(text):
    require(isinstance(text,str) and len(text.encode())<=65536 and '\x00' not in text,'Invalid native RTSP configuration.')
    cfg=configparser.ConfigParser(interpolation=None,strict=True)
    try:cfg.read_string(text)
    except configparser.Error:raise Stop('Ambiguous native RTSP configuration; no changes made.') from None
    require(cfg.has_section('recordinfo'),'Missing native recording section.')
    return cfg

def update(text,values):
    """Replace only requested recording keys, retaining unrelated bytes/comments."""
    parse(text)
    require(set(values)<= {'nas_enable','nas_type','nas_auth_mode','nas_auth_user','nas_auth_passwd'},'Unsupported RTSP setting.')
    require(all(isinstance(v,str) and '\n' not in v and '\r' not in v and '\x00' not in v for v in values.values()),'Invalid RTSP value.')
    newline='\r\n' if '\r\n' in text else '\n'
    rows=text.splitlines(keepends=True);result=[];inside=False;seen=set()
    def missing():
        if result and not result[-1].endswith(('\n','\r')):result[-1]+=newline
        for key,value in values.items():
            if key not in seen:result.append(key+'='+value+newline);seen.add(key)
    for line in rows:
        section=re.match(r'\s*\[([^]]+)\]',line)
        if section:
            if inside:missing()
            inside=section[1]=='recordinfo'
        key=re.match(r'\s*([^=\s]+)\s*=',line)
        if inside and key and key[1] in values:
            name=key[1];seen.add(name)
            line=name+'='+values[name]+newline
        result.append(line)
    if inside:missing()
    out=''.join(result);cfg=parse(out)
    require(all(cfg.get('recordinfo',k)==v for k,v in values.items()),'RTSP settings did not round-trip.')
    return out

def desired(text,action,username=None,password=None):
    require(action in ('enable','disable','rotate'),'Unknown RTSP configuration action.')
    cfg=parse(text);section=cfg['recordinfo']
    require(action!='disable' or (username is None and password is None),'Credential options cannot be used with disable.')
    if action=='disable':return {'nas_enable':'0'}
    if username is not None:require(re.fullmatch(r'[A-Za-z0-9_]{1,16}',username),'Use 1–16 letters, numbers or underscores for the RTSP username.')
    if password is not None:require(re.fullmatch(r'[A-Za-z0-9]{8,16}',password),'Use 8–16 letters or numbers for the RTSP password.')
    user=username or section.get('nas_auth_user') or 'eufy'
    old=section.get('nas_auth_passwd','')
    keep=(action=='enable' and password is None and old and section.get('nas_auth_mode') in ('1','2'))
    secret=password if password is not None else old if keep else ''.join(secrets.choice(string.ascii_letters+string.digits) for _ in range(16))
    mode=section.get('nas_auth_mode') if keep else '2'
    return {'nas_enable':'1','nas_type':'1','nas_auth_mode':mode,'nas_auth_user':user,'nas_auth_passwd':secret}

def configure(target,action,ssh,*,apply=False,username=None,password=None):
    if action=='recover':
        require(username is None and password is None,'Credential options cannot be used with recover.')
        return recover(target,ssh,apply)
    require(apply or password is None,'Supply a password only with --apply; it is never shown in a plan.')
    current=ssh(target,'cat '+PRIMARY);values=desired(current,action,username,password)
    # Never include the generated or existing secret in the returned plan.
    plan={'action':action,'camera_changes':apply,'authentication':action!='disable',
          'effective':'next normal reboot','reboot_required':True,'credentials_revealed':False}
    if not apply:return plan
    label=ssh(target,'cat /userdata/user_info/ota_label')
    require(label=='\x00'*4,'An update is pending or unrecognized; RTSP settings were not changed.')
    backup=ssh(target,'cat '+BACKUP)
    originals=[current,backup];updated=[update(text,values) for text in originals]
    hashes=[hashlib.md5(x.encode()).hexdigest() for x in originals]
    token=secrets.token_hex(12);stage='/userdata/user_info/.eufy-rtsp-'+token
    lock=LOCK
    # Fixed paths and generated hexadecimal names only; credentials travel on stdin.
    journal={'stage':stage,'original':hashes,'updated':[hashlib.md5(x.encode()).hexdigest() for x in updated]}
    ssh(target,'set -e; umask 077; test ! -e '+stage+'; test ! -L '+stage+'; test ! -L '+lock+'; mkdir '+lock+'; '
        'cat > '+lock+'/transaction.json.new; sync; mv '+lock+'/transaction.json.new '+lock+'/transaction.json; sync; mkdir '+stage,
        input=json.dumps(journal).encode())
    committed=False
    try:
        for i,text in enumerate(updated):
            path=stage+'/new'+str(i)
            ssh(target,'set -e; umask 077; cat > '+path+'; chmod 600 '+path,input=text.encode())
            require(ssh(target,'cat '+path)==text,'Staged RTSP settings failed readback.')
        script='set -e; '
        for i,path in enumerate((PRIMARY,BACKUP)):
            script+='test -f '+path+'; test ! -L '+path+'; test "$(md5sum '+path+' | awk \'{print $1}\')" = '+hashes[i]+'; '
        script+='cp -p '+PRIMARY+' '+stage+'/old0; cp -p '+BACKUP+' '+stage+'/old1; sync; '
        script+='mv '+stage+'/new0 '+PRIMARY+'; '
        script+='if ! mv '+stage+'/new1 '+BACKUP+'; then cp -p '+stage+'/old0 '+PRIMARY+'; sync; exit 1; fi; sync'
        ssh(target,script)
        for path,text in zip((PRIMARY,BACKUP),updated):require(ssh(target,'cat '+path)==text,'RTSP settings changed during verification; inspect before rebooting.')
        committed=True
    except Exception:
        try:recover(target,ssh,True)
        except Exception:raise Stop('RTSP configuration is unfinished. Run the RTSP recover action before retrying; do not reboot yet.') from None
        raise Stop('RTSP configuration did not complete; original settings were restored. No reboot requested.') from None
    finally:
        # Retain originals on any uncertain result. A later attempt must not
        # assume that this cross-filesystem change completed atomically.
        if committed:ssh(target,'set -e; rm -f '+stage+'/old0 '+stage+'/old1; rmdir '+stage+'; rm '+lock+'/transaction.json; rmdir '+lock)
    return {**plan,'saved_and_readback_verified':True,'enabled':action!='disable'}
