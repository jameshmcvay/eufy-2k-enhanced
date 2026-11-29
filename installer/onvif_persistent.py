"""Optional internal-flash ONVIF package. Never modifies firmware or reboots."""
import hashlib,io,json,re,tarfile
from pathlib import Path
from common import HERE,Stop,require
STATE='/data/eufy-onvif'
READY='''test ! -e /data/eufy-streaming/boot-pending && test ! -e /data/eufy-streaming/trial
test "$(cat /tmp/eufy-streaming/status)" = confirmed
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
test ! -e /userdata/user_info/.eufy-motion-lock
awk '$2=="/data" && $3=="jffs2" && $4~/(^|,)rw(,|$)/ {ok=1} END{exit !ok}' /proc/mounts
'''


def bundle(model,package=None):
    """Files and identity of the persistent package this toolkit installs on one model."""
    from onvif import prepare,verified_package,configuration
    template=configuration(model,'wlan0','user','password')
    template='\n'.join('user=' if line.startswith('user=') else 'password=' if line.startswith('password=') else line for line in template.splitlines())+'\n'
    folder,record=verified_package(package if package else prepare())
    files={('package/'+name):(folder/name).read_bytes() for name in record['files']}
    files.update({'service.sh':(HERE/'assets/onvif_service.sh').read_bytes(),
                  'config.awk':(HERE/'assets/onvif_config.awk').read_bytes(),
                  'template.conf':template.encode(),'version':b'1\n'})
    digest=hashlib.sha256(b''.join(name.encode()+b'\0'+hashlib.sha256(data).digest() for name,data in sorted(files.items()))).hexdigest()
    return folder,files,digest


def toolkit_id(model):
    """Identity of the already prepared package, or None when none is prepared."""
    from onvif import cached_package
    package=cached_package()
    if package is None or model not in ('T8400P','T8410P'):return None
    return bundle(model,package)[2]


def owner_requirements(target,ssh,rtsp):
    from onvif import configuration
    from motion import status
    motion=status(target,ssh)
    require(motion['runtime']['enabled'] and not motion['unfinished_transaction'],'Enable motion before ONVIF.')
    credentials=rtsp(target,True)
    require(credentials['enabled'] and credentials['authentication'],'Enable authenticated RTSP before ONVIF.')
    # Validate credentials, but never persist a second copy: startup reads native INI.
    configuration(target['model'],'wlan0',credentials['username'],credentials['password'])


def refresh(target,ssh,rtsp,apply=False,package=None):
    """Replace an enabled package that differs from the one this toolkit builds."""
    plan={'action':'refresh','camera_changes':False,'firmware_written':False,'reboot_required':False}
    rows=ssh(target,'if test -f '+STATE+'/enabled; then echo enabled; else echo disabled; fi\ncat '+STATE+'/package-id 2>/dev/null || echo absent').split()
    require(len(rows)==2 and rows[0] in ('enabled','disabled'),'Unexpected ONVIF package state; nothing changed.')
    if rows[0]!='enabled':return {**plan,'persistent':False,'package_current':None}
    digest=bundle(target['model'],package)[2]
    plan.update(persistent=True,installed_package_id=rows[1],toolkit_package_id=digest,package_current=rows[1]==digest)
    if rows[1]==digest or not apply:return plan
    # Everything enable needs is checked before the old package is removed.
    owner_requirements(target,ssh,rtsp)
    require(ssh(target,'if ('+READY.strip().replace('\n',' && ')+') >/dev/null 2>&1; then echo ready; else echo busy; fi').strip()=='ready',
            'The camera is not ready for an ONVIF package change: streaming must be confirmed with no pending trial. The installed package was kept.')
    configure(target,'disable',ssh,rtsp,True)
    try:result=configure(target,'enable',ssh,rtsp,True,package)
    except Stop as e:
        raise Stop('The old ONVIF package was removed but the new one was not installed, so ONVIF is off. '+str(e)+' Install it with: eufyctl onvif CAMERA enable --apply') from None
    return {**plan,'camera_changes':True,'package_current':True,'installed_package_id':result['package_id'],'replaced_package_id':rows[1]}


def configure(target,action,ssh,rtsp,apply=False,package=None):
    require(action in ('enable','disable'),'Unknown persistent ONVIF action.')
    plan={'action':action,'camera_changes':False,'persistent':action=='enable',
          'firmware_written':False,'reboot_required':False,
          'storage':'optional internal /data package','disabled_by_default':True,'required_boot_hook_version':1}
    if not apply:return plan
    require(ssh(target,'cat /system/streaming-v1/onvif-version 2>/dev/null || echo absent').strip()=='1',
            'Install firmware with the ONVIF boot hook first. No setting changed.')
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,'An update is pending; ONVIF change refused.')
    if action=='disable':
        ssh(target,'''set -eu
state=/data/eufy-onvif
test ! -L "$state"
if test -d "$state"; then
 test "$(cat "$state/version")" = 1
 rm -f "$state/enabled"
 sync
 n=0
 while test -d /tmp/eufy-onvif-service && test "$n" -lt 20; do sleep 1; n=$((n+1)); done
 test ! -e /tmp/eufy-onvif-service
 test ! -e /tmp/eufy-onvif
 rm -rf "$state"
 sync
fi
''',timeout=30)
        return {**plan,'camera_changes':True,'package_removed':True}
    owner_requirements(target,ssh,rtsp)
    folder,files,digest=bundle(target['model'],package)
    files['package-id']=(digest+'\n').encode()
    files['manifest.md5']=''.join(hashlib.md5(data).hexdigest()+'  '+name+'\n' for name,data in sorted(files.items())).encode()
    total=sum(map(len,files.values()))
    require(total<2*1024*1024,'Optional package exceeds size limit.')
    buf=io.BytesIO()
    with tarfile.open(fileobj=buf,mode='w') as t:
        for name,data in files.items():
            info=tarfile.TarInfo(name);info.size=len(data);info.mode=0o700 if name=='service.sh' or name.startswith('package/') and '/' not in name[8:] and (folder/name[8:]).stat().st_mode&0o111 else 0o600
            t.addfile(info,io.BytesIO(data))
    command='''set -eu
umask 077
state=/data/eufy-onvif
test ! -L "$state"
test ! -e /tmp/eufy-onvif-service && test ! -e /tmp/eufy-onvif
@READY@test ! -e "$state"
free=$(/bin/busybox df -k /data | awk 'END {print $4}')
case "$free" in ''|*[!0-9]*) exit 1;; esac
if test "$free" -lt @NEEDED@; then
 printf 'EUFY_ONVIF_NO_SPACE:%s\\n' "$free"
 exit 0
fi
stage=$(mktemp -d /data/.eufy-onvif.XXXXXX)
trap 'rm -rf "$stage"' EXIT
/bin/busybox tar -xf - -C "$stage"
(cd "$stage" && md5sum -c manifest.md5 >/dev/null)
test "$(cat "$stage/package-id")" = @DIGEST@
sync
mv "$stage" "$state"
: > "$state/enabled"
sync
# Detach only the reviewed boot hook; do not hold the SSH connection open.
(trap '' HUP; exec /system/streaming-v1/onvif.sh) </dev/null >/dev/null 2>&1 &
'''.replace('@READY@',READY).replace('@NEEDED@',str((total+1023)//1024+768)).replace('@DIGEST@',digest)
    # Refuse an existing package rather than overwrite a running/unknown version.
    require(ssh(target,'if test -e '+STATE+'; then echo present; else echo absent; fi').strip()=='absent',
            'An ONVIF package already exists. Disable it before replacing it; no package was overwritten.')
    response=ssh(target,command,input=buf.getvalue(),timeout=60).strip()
    shortage=re.fullmatch(r'EUFY_ONVIF_NO_SPACE:([0-9]+)',response)
    require(not shortage,
            'Not enough internal storage for ONVIF: '+(shortage.group(1) if shortage else '?')+
            ' KiB available; '+str((total+1023)//1024+768)+
            ' KiB required including the 768 KiB reserve. No package was installed.')
    require(not response,'Unexpected ONVIF installation response; inspect camera status before retrying.')
    require(ssh(target,'cat '+STATE+'/package-id').strip()==digest,'ONVIF package readback failed.')
    return {**plan,'camera_changes':True,'package_id':digest,'startup_requested':True,
            'note':'Inspect ONVIF status; camera readiness and native credentials are monitored.'}
