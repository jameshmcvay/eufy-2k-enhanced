"""Named camera control without Eufy credentials or unpinned SSH enrollment."""
import configparser
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import struct
import time
from urllib.parse import quote
from common import HERE, Stop, require, private_dir, save, load, ipv4, lock, camera_label

# Vendor home_security this toolkit knows: 2.3.2.6 (current base) and 2.3.2.4 (earlier
# images, so they can still be inspected and updated). SSH pins the peer.
STOCK_MD5={'d7e9fbdc10e624ea6e7fa1466dd2f5b6':'2.3.2.6','38fa5e1a9f288242b3f4921b11ae1643':'2.3.2.4'}
REMOTE='/data/eufy-control'


def alias(name):
    require(isinstance(name,str) and re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}',name),'Use a short camera name containing letters, digits, underscores or hyphens.')
    return name


def directory(path):
    path=Path(path).expanduser().absolute();path.mkdir(parents=True,exist_ok=True,mode=0o700)
    return private_dir(path)


def ssh(target,command,*,input=None,timeout=20,binary=False):
    host=ipv4(target['host']);port=target['port']
    require(type(port) is int and 1<=port<=65535,'Invalid SSH port.')
    key=Path(target['key']);known=Path(target['known_hosts'])
    require(key.is_file() and not key.is_symlink() and key.stat().st_uid==os.getuid() and not key.stat().st_mode&0o077,'SSH private key must be owned by you and private.')
    require(known.is_file() and not known.is_symlink(),'An existing trusted known_hosts file is required.')
    args=['ssh','-F','/dev/null','-p',str(port),'-i',str(key),'-o','IdentitiesOnly=yes','-o','IdentityAgent=none',
          '-o','BatchMode=yes','-o','ConnectTimeout=5','-o','ServerAliveInterval=5','-o','StrictHostKeyChecking=yes',
          '-o','UserKnownHostsFile='+str(known),'-o','GlobalKnownHostsFile=/dev/null','root@'+host,command]
    from ssh_errors import execute
    result=execute(args,input=input,timeout=timeout)
    return result if binary else result.decode()


def parse_ini(text):
    p=configparser.ConfigParser(interpolation=None,strict=False);p.read_string(text);return p


def identity(target):
    cfg=parse_ini(ssh(target,'cat /param/dev_info/nv.ini'))
    sn=cfg.get('dev_info','indoor_sn',fallback='').strip()
    require(re.fullmatch(r'T84[01]0P[A-Z0-9]{8,20}',sn),'Unsupported camera identity.')
    digest=hashlib.sha256(sn.encode()).hexdigest()
    require(not target.get('identity_sha256') or digest==target['identity_sha256'],'Camera identity changed. No configuration changes made.')
    require(ssh(target,'md5sum /system/bin/home_security').split()[0] in STOCK_MD5,'Camera executable is not a reviewed vendor base (2.3.2.4 or 2.3.2.6).')
    return {'model':sn[:6],'identity_sha256':digest}


def target_load(root,name):
    path=root/(alias(name)+'.json')
    require(path.exists(),'Camera is not enrolled. Run eufyctl enroll with its existing SSH key and trusted known_hosts file.')
    t=load(path);require(t.get('schema')==1,'Unsupported saved camera schema.')
    identity(t)
    return t


def enroll_installation(state,root,name=None):
    """Hand a confirmed installation to local controls without copying secrets."""
    from common import session
    state=private_dir(state);root=directory(root)
    require(load(state/'state.json').get('phase')=='confirmed','Verified streaming startup is required before automatic enrollment.')
    target=session(state);confirmation=load(state/'confirmed.json');network=load(state/'network.json')
    expected=hashlib.sha256(target['station_sn'].encode()).hexdigest()
    require(load(state/'build.json').get('target_id_sha256')==expected,'Installation image belongs to another camera.')
    require(confirmation.get('profile',{}).get('profile_matches') is True,'Confirmed streaming profile evidence is missing.')
    candidate={'schema':1,'host':ipv4(network['camera_ip']),'port':2222,'key':str(state/'ssh_key'),
               'known_hosts':str(state/'known_hosts'),'model':target['station_sn'][:6],'identity_sha256':expected}
    require(identity(candidate)['identity_sha256']==expected,'Installed camera identity changed before enrollment.')
    with lock(root):
        if name is None:
            existing=[path.stem for path in root.glob('*.json') if load(path).get('identity_sha256')==expected]
            require(len(existing)<=1,'Several aliases refer to this camera; resume with --name to choose one.')
            name=existing[0] if existing else target['station_sn'][:6].lower()+'-'+target['station_sn'][-4:].lower()
        name=alias(name);path=root/(name+'.json')
        if path.exists():
            previous=load(path)
            require(previous.get('identity_sha256')==expected,'That camera name belongs to another camera. Resume with a different --name.')
            if previous!=candidate:save(state/'enrollment-before.json',previous)
        save(path,candidate)
    return name


def settings(target):
    command="""printf 'control_version='; cat /system/streaming-v1/control-version 2>/dev/null || echo absent
printf 'network_boot_version='; cat /system/streaming-v1/network-boot-version 2>/dev/null || echo absent
printf 'network_boot_trial_armed='; if test -f /data/eufy-control/network-boot-trial; then echo yes; else echo no; fi
printf 'updater_disabled='; if test -f /data/eufy-control/updater-disabled; then echo yes; else echo no; fi
printf 'updater_running='; if pidof upgrade >/dev/null; then echo yes; else echo no; fi
printf 'cloud_version='; cat /system/streaming-v1/cloud-version 2>/dev/null || echo absent
printf 'cloud_disabled='; if test -f /data/eufy-control/cloud-disabled; then echo yes; else echo no; fi
printf 'cloud_runtime='; if awk '$2=="/etc/hosts" {found=1} END {exit !found}' /proc/mounts; then echo blocked; else echo enabled; fi
printf 'network_configured='; cat /data/eufy-control/network-mode 2>/dev/null || echo online
printf 'network_runtime='; if test -d /tmp/eufy-local-only; then echo trial_or_active; else echo inactive; fi
printf 'boot_status='; cat /tmp/eufy-streaming/status 2>/dev/null || echo unknown
printf 'boot_id='; cat /proc/sys/kernel/random/boot_id
printf 'rtsp_resolution='; cat /tmp/eufy-streaming/rtsp-resolution 2>/dev/null || echo 1080p
push=$(pidof pushMuxer || :)
printf 'rtsp_pid=%s\n' "$push"
printf 'rtsp_start_ticks='
case "$push" in ''|*[!0-9]*) echo unknown;; *) awk '{print $22}' /proc/$push/stat;; esac
mode=$(cat /tmp/eufy-streaming/audio-stream-mode 2>/dev/null || echo off)
codec=$(cat /tmp/eufy-streaming/video-codec 2>/dev/null || echo h264)
module=
case "$mode:$codec" in
 off:h264) module=/tmp/eufy-rtsp-pcm-lc-v2.so;;
 plain48:h264|record48:h264|stream48:h264) module=/system/streaming-v1/rtsp-lc48.so;;
 plain48:h265|record48:h265|stream48:h265) module=/system/streaming-v1/rtsp-hevc.so;;
esac
printf 'rtsp_audio_module=%s\n' "$module"
printf 'audio_converter_loaded='
case "$push" in ''|*[!0-9]*) echo no;;
*) if test -n "$module" && awk -v module="$module" '$NF==module {found=1} END {exit !found}' /proc/$push/maps; then echo yes; else echo no; fi;; esac
"""
    rows=dict(line.split('=',1) for line in ssh(target,command).splitlines() if '=' in line)
    if rows.get('control_version') in ('1','2'):
        runtime=json.loads(ssh(target,'name=streaming-launch; if test "$(cat /tmp/eufy-streaming/quality 2>/dev/null)" = balanced; then name=streaming-launch-balanced; fi; /system/streaming-v1/$name inspect $(pidof home_security); code=$?; test "$code" = 0 -o "$code" = 4'))
        rows['updater_runtime']='blocked' if runtime.get('updater_blocked') else ('enabled' if runtime.get('updater_stock') else 'unknown')
        rows['updater_pending_reboot']=(rows.get('updater_disabled')=='yes') != bool(runtime.get('updater_blocked'))
    rows['cloud_pending_reboot']=rows.get('cloud_version')=='1' and (rows.get('cloud_disabled')=='yes')!=(rows.get('cloud_runtime')=='blocked')
    return rows


def rtsp(target,reveal=False,url_only=False):
    require(not url_only or reveal,'--url-only requires --reveal; the URL may contain a password.')
    cfg=parse_ini(ssh(target,'cat /userdata/user_info/record.ini'));s='recordinfo'
    enabled=cfg.get(s,'nas_enable',fallback='')=='1';mode=cfg.get(s,'nas_auth_mode',fallback='')
    require(mode in ('0','1','2'),'Unrecognized RTSP authentication mode; refusing to guess.')
    user=cfg.get(s,'nas_auth_user',fallback='');password=cfg.get(s,'nas_auth_passwd',fallback='')
    if mode!='0':require(user and password,'Native RTSP credentials are incomplete.')
    base=ipv4(target['host'])+':554/live0'
    credentials=(quote(user,safe='')+':'+quote(password,safe='')+'@') if mode!='0' else ''
    url='rtsp://'+credentials+base
    if url_only:return url
    return {'enabled':enabled,'authentication':mode!='0','username':user if reveal else ('[hidden]' if mode!='0' else None),
            'password':password if reveal and mode!='0' else ('[hidden]' if mode!='0' else None),
            'url':url if reveal or mode=='0' else 'rtsp://[hidden]@'+base,'credentials_revealed':reveal}

def clock_status(target):
    """Bound clock offset by the complete SSH round trip; never set camera time."""
    command="""printf 'epoch='; date -u +%s
printf 'uptime='; awk '{print $1}' /proc/uptime
printf 'rtc_device='; if test -c /dev/rtc -o -c /dev/rtc0; then echo present; else echo absent; fi
printf 'ntpd_running='; if pidof ntpd >/dev/null; then echo yes; else echo no; fi
printf 'clock_version='; cat /system/streaming-v1/clock-version 2>/dev/null || echo absent
printf 'clock_server='; if test -f /data/eufy-control/time-server; then cat /data/eufy-control/time-server; else echo; fi
printf 'clock_runtime_server='; if test -f /tmp/eufy-clock/server; then cat /tmp/eufy-clock/server; else echo; fi
printf 'clock_state='; cat /tmp/eufy-clock/status 2>/dev/null || echo absent
printf 'clock_tracking='; if test -S /tmp/eufy-clock/chronyd.sock; then /bin/busybox timeout -t 3 -s KILL /system/streaming-v1/chronyc -c -n -h /tmp/eufy-clock/chronyd.sock tracking 2>/dev/null || :; else echo; fi
"""
    before=time.time();start=time.monotonic()
    raw=ssh(target,command)
    elapsed=time.monotonic()-start;after=time.time()
    require(abs(after-before-elapsed)<1,'Host clock changed during measurement; retry the clock check.')
    values=dict(line.split('=',1) for line in raw.splitlines() if '=' in line)
    require(re.fullmatch(r'[0-9]{1,12}',values.get('epoch','')),'Camera returned an invalid clock value.')
    require(re.fullmatch(r'[0-9]+(?:\.[0-9]+)?',values.get('uptime','')),'Camera returned invalid uptime.')
    epoch=int(values['epoch'])
    # date has whole-second precision, and execution happened somewhere inside
    # this interval. Do not call a running daemon proof of NTP synchronization.
    low=epoch-after;high=epoch+1-before
    from timekeeping import service_status
    return {'camera_changes':False,'camera_epoch_seconds':epoch,'uptime_seconds':float(values['uptime']),
            'offset_from_host_seconds':{'minimum':round(low,3),'maximum':round(high,3)},
            'within_five_seconds_of_host':low>=-5 and high<=5,
            'rtc_device_visible':values.get('rtc_device')=='present',
            'ntpd_running':values.get('ntpd_running')=='yes',
            'time_source_verified':False,'cold_boot_timekeeping_verified':False,
            'local_time_service':service_status(values,epoch)}

def clock_set(target,apply=False,journal=None):
    """Set the camera's system time from this computer, in UTC, leaving its timezone alone, then measure again.
    A one-off correction: it says nothing about the camera keeping time by itself."""
    boot=ssh(target,'cat /proc/sys/kernel/random/boot_id').strip()
    require(re.fullmatch(r'[0-9a-f-]{36}',boot),'Invalid camera boot identity.')
    before=clock_status(target)
    plan={'action':'set','camera_changes':False,'boot':boot,'before_offset_seconds':before['offset_from_host_seconds'],
          'timezone_changed':False,'persistent_timekeeping_verified':False}
    if not apply:return plan
    # The timezone setting itself, not its abbreviation: that changes with the date across a DST boundary.
    read_zone="if test -f /etc/TZ; then cat /etc/TZ; else echo unset; fi"
    zone=ssh(target,read_zone).strip()
    # Written down before the clock is touched: if the reply is lost, the attempt to set it is still on record.
    if journal:journal({**plan,'outcome':'requested','timezone':zone,'time':time.time()})
    stamp=time.strftime('%Y-%m-%d %H:%M:%S',time.gmtime(time.time()+0.5))
    # Guarded by the boot it was recorded against: a camera that restarted in between is not touched.
    ssh(target,'test "$(cat /proc/sys/kernel/random/boot_id)" = '+boot+" && date -u -s '"+stamp+"' >/dev/null")
    after=clock_status(target)
    require(ssh(target,'cat /proc/sys/kernel/random/boot_id').strip()==boot,'Camera rebooted while its clock was being set; check it again.')
    require(ssh(target,read_zone).strip()==zone,'The camera timezone changed while its clock was being set; inspect it.')
    require(after['within_five_seconds_of_host'],'The camera clock is still not within 5 s of this computer after setting it.')
    result={**plan,'camera_changes':True,'outcome':'verified','after_offset_seconds':after['offset_from_host_seconds'],'timezone':zone,'time':time.time()}
    if journal:journal(result)
    return result

def reboot(target,apply=False):
    from rtsp_config import LOCK
    before=ssh(target,'cat /proc/sys/kernel/random/boot_id').strip()
    require(re.fullmatch(r'[0-9a-f-]{36}',before),'Invalid camera boot identity.')
    from motion import LOCK as MOTION_LOCK
    from osd import LOCK as OSD_LOCK
    label=ssh(target,'test ! -e '+LOCK+' && test ! -e '+MOTION_LOCK+' && test ! -e '+OSD_LOCK+' && cat /userdata/user_info/ota_label')
    require(label=='\x00'*4,'An update is pending or unrecognized; reboot refused.')
    pending=ssh(target,'''set -eu
state=/data/eufy-streaming
for marker in boot-pending recording-boot-pending capture-boot-pending tuning-boot-pending; do
    if test -e "$state/$marker" || test -L "$state/$marker"; then echo pending; exit 0; fi
done
echo clear
''').strip()
    require(pending in ('pending','clear'),'Streaming startup state is unknown; reboot refused.')
    trial=pending=='pending'
    if not apply:return {'action':'reboot','camera_changes':False,'unconfirmed_streaming_will_fall_back':trial}
    from recording_status import stop_for_restart
    recording_stop=stop_for_restart(target,ssh)
    try:ssh(target,'sync; reboot',timeout=10)
    except Stop:pass # A closed SSH session is expected; only a new identity proves boot.
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        try:
            identity(target)
            after=ssh(target,'cat /proc/sys/kernel/random/boot_id').strip()
            if re.fullmatch(r'[0-9a-f-]{36}',after) and after!=before:
                return {'action':'reboot','new_boot_verified':True,'streaming_playback_verified':False,
                        'unconfirmed_streaming_fallback_expected':trial,'recording_stop':recording_stop}
        except Stop:pass
        time.sleep(3)
    raise Stop('New boot not verified. No second reboot was requested; inspect camera reachability.')


def deploy_helper(target):
    source=(HERE/'assets/local_network.sh').read_bytes();digest=hashlib.md5(source).hexdigest()
    # Only a fixed local source is uploaded. No account/session material enters it.
    command=f"set -e; umask 077; test ! -L {REMOTE}; mkdir -p {REMOTE}; chmod 700 {REMOTE}; test ! -L {REMOTE}/network.sh.new; cat > {REMOTE}/network.sh.new; test \"$(md5sum {REMOTE}/network.sh.new | awk '{{print $1}}')\" = {digest}; chmod 700 {REMOTE}/network.sh.new; mv {REMOTE}/network.sh.new {REMOTE}/network.sh"
    ssh(target,command,input=source)


def connected_network(target):
    lines=ssh(target,'ip -4 addr show dev wlan0').splitlines()
    addresses=[ipaddress.ip_interface(m[1]) for l in lines if (m:=re.search(r'\binet ([0-9.]+/\d+)',l))]
    matches=[a for a in addresses if str(a.ip)==target['host']]
    require(len(matches)==1 and matches[0].network.prefixlen>=16,'Expected one private wlan0 subnet, /16 or narrower.')
    # Cross-subnet SSH might be cut off by the strict same-subnet mode.
    peer=ssh(target,'printf "%s" "$SSH_CONNECTION"').split()
    require(peer and ipaddress.ip_address(peer[0]) in matches[0].network,'Run the local-only trial from the camera’s own subnet to preserve SSH recovery.')
    return str(matches[0].network)


def network(target,action,apply=False,seconds=None):
    require(action!='confirm','Persistent network isolation is disabled after a T8410 reboot lockout. No camera commands sent; recovery and a validated boot rollback are required before re-enabling it.')
    # Boot admission can take 480 seconds. The live-trial default would expire
    # before playback becomes available; leave two minutes for its checks.
    if seconds is None:seconds=600 if action=='boot-trial' else 180
    require(type(seconds) is int and 60<=seconds<=600,'Trial duration must be 60..600 seconds.')
    require(action!='boot-trial' or seconds>=180,'Boot trials need 180..600 seconds for startup and recovery checks.')
    current=settings(target)
    if action=='status':
        current['routing']=ssh(target,'ip rule show; ip route show table 246').strip().splitlines()
        current['ipv6_disabled']=ssh(target,'cat /proc/sys/net/ipv6/conf/all/disable_ipv6').strip()=='1'
        return current
    plan={'action':action,'camera_changes':apply,'ipv4_scope':'RFC1918 private networks and local discovery','ipv6_disabled_in_local_only':True,
          'dns':'standard resolver disabled; DHCP resolver updates preserved; multicast discovery preserved','rollback_seconds':seconds if action in ('local-only','boot-trial') else None,
          'persistent_isolation_available':False}
    if action=='boot-trial':
        plan.update(effective='next boot only',reboot_requested=False,
                    installed_boot_hook_available=current.get('network_boot_version')=='1')
    if not apply:return plan
    if action=='boot-trial':
        require(current.get('network_boot_version')=='1','Install and validate the candidate with its bounded boot-trial hook first. No setting changed.')
        require(current.get('boot_status')=='confirmed','Confirm the streaming profile before testing boot isolation.')
        label=ssh(target,'test ! -e /data/eufy-streaming/boot-pending && test ! -e /data/eufy-streaming/trial && cat /userdata/user_info/ota_label')
        require(label=='\x00'*4,'A streaming trial or firmware update is pending; boot isolation refused.')
        expected=hashlib.md5((HERE/'assets/local_network.sh').read_bytes()).hexdigest()
        require(ssh(target,'md5sum /system/streaming-v1/network.sh').split()[0]==expected,'Installed boot policy differs from this toolkit; use its matching toolkit before arming a trial.')
    subnet=connected_network(target) if action in ('local-only','boot-trial') else 'unused'
    if action in ('local-only','boot-trial'):
        require(current.get('audio_converter_loaded')=='yes','RTSP converter is not loaded. Restore streaming health before testing isolation.')
    deploy_helper(target)
    args={'local-only':['trial',subnet,str(seconds)],'boot-trial':['arm-boot',subnet,str(seconds)],'online':['online'],'confirm':['confirm']}[action]
    result=ssh(target,'sh '+REMOTE+'/network.sh '+' '.join(shlex.quote(a) for a in args),timeout=30)
    return {'result':result.strip(),'status':settings(target)}


def updater(target,action,apply=False):
    current=settings(target)
    if action=='status':return current
    plan={'action':action,'camera_changes':apply,'effective':'next reboot','persistent_hook_installed':current.get('control_version') in ('1','2')}
    if not apply:return plan
    require(current.get('control_version') in ('1','2'),'Updater control requires a validated control-enabled firmware image; the installed revision has no enforcement hook. No setting changed.')
    label=ssh(target,'if test -f /userdata/user_info/ota_label; then cat /userdata/user_info/ota_label; fi').encode()
    require(not label or (len(label)==4 and struct.unpack('<I',label)[0]==0),'Native OTA state is pending or unrecognized. Do not reboot or change updater policy until inspected.')
    # Never kill or pause an updater that could be writing flash.
    command='set -e; umask 077; test ! -L '+REMOTE+'; mkdir -p '+REMOTE+'; '
    command+=('touch '+REMOTE+'/updater-disabled' if action=='disable' else 'rm -f '+REMOTE+'/updater-disabled')
    ssh(target,command+'; sync')
    return {'configured':action,'effective':'after a normal reboot','running_process_untouched':True}


def cloud(target,action,apply=False):
    current=settings(target)
    if action=='status':return current
    plan={'action':action,'camera_changes':apply,'effective':'next reboot','persistent_hook_installed':current.get('cloud_version')=='1'}
    if not apply:return plan
    require(current.get('cloud_version')=='1','Cloud name control requires a firmware image with the cloud hook; the installed revision has none. No setting changed.')
    command='set -e; umask 077; test ! -L '+REMOTE+'; mkdir -p '+REMOTE+'; '
    command+=('touch '+REMOTE+'/cloud-disabled' if action=='disable' else 'rm -f '+REMOTE+'/cloud-disabled')
    ssh(target,command+'; sync')
    return {'configured':action,'effective':'after a normal reboot'}


def dispatch(a):
    # Refuse before target_load performs even an identity read over SSH.
    require(not (a.command=='network' and a.action=='confirm'),'Persistent network isolation is disabled after a T8410 reboot lockout. No camera commands sent.')
    if a.command=='clock':
        from timekeeping import validate_options
        validate_options(getattr(a,'action','status'),getattr(a,'server',None),getattr(a,'seconds',5),getattr(a,'apply',False))
    if a.command=='profile':
        from tuning import validate
        validate(a.action,a.apply)
    if a.command=='timing':
        from timing import validate
        validate(a.action,a.apply)
    if a.command=='onvif':
        from onvif import validate
        validate(a.action,a.apply,a.seconds)
    root=directory(a.config_dir)
    if a.command=='check':
        # Decode is read-only and checks boot/process continuity itself. Do not
        # prevent status or credential retrieval during a long playback check.
        with lock(root):t=target_load(root,a.camera)
        from check import streaming
        return streaming(t,a.seconds,settings=settings,rtsp=rtsp,ssh=ssh)
    if a.command=='onvif' and a.action=='trial':
        # The bounded service need not hold the host configuration lock while
        # the owner retrieves credentials or inspects status in another terminal.
        with lock(root):t=target_load(root,a.camera)
        from onvif import configure
        return configure(t,a.action,ssh,rtsp,apply=a.apply,seconds=a.seconds,package=a.package)
    with lock(root):
        if a.command=='list':
            entries=[]
            for path in sorted(root.glob('*.json')):
                t=load(path)
                require(t.get('schema')==1,'Unsupported saved camera schema.')
                entries.append({'camera':alias(path.stem),'description':camera_label(t),'host':ipv4(t['host'])})
            return {'cameras':entries,'camera_contacted':False,'reachability_checked':False}
        if a.command=='enroll':
            name=alias(a.camera);path=root/(name+'.json');require(not path.exists(),'That camera name is already enrolled; existing bindings are not overwritten.')
            t={'schema':1,'host':ipv4(a.host),'port':a.port,'key':str(a.key.expanduser().absolute()),'known_hosts':str(a.known_hosts.expanduser().absolute())}
            t.update(identity(t));save(path,t)
            return {'camera':name,'model':t['model'],'enrolled':True,'camera_changes':False}
        if a.command=='onvif' and a.action=='prepare':
            from onvif import prepare
            return {'package':str(prepare()),'camera_contacted':False,'experimental':True}
        t=target_load(root,a.camera)
        if a.command=='status':
            import video_codec,quality,recording_status,resolution
            from onvif import configure as onvif
            try:optional=onvif(t,'status',ssh,rtsp)
            except Stop:optional={'persistent':True,'service':'unknown'}
            return {'camera':a.camera,'description':camera_label(t),'model':t['model'],
                    **settings(t),'rtsp':rtsp(t),'onvif':optional,'codec':video_codec.status(t,ssh),
                    'quality':quality.status(t,ssh),'recording':recording_status.status(t,ssh),
                    'resolution':resolution.status(t,ssh)}
        if a.command=='profile':
            from tuning import configure
            return configure(t,a.action,ssh,apply=a.apply)
        if a.command=='clock':
            if getattr(a,'action','status')=='probe':
                from timekeeping import probe
                return probe(t,a.server,a.seconds,ssh)
            if getattr(a,'action','status') in ('configure','disable'):
                from timekeeping import configure
                return configure(t,a.action,a.server,a.seconds,a.apply,ssh)
            if getattr(a,'action','status')=='set':
                # A correction made while an update waits on this boot's clock stays with that update.
                from root_update import record_clock_correction
                recorded=[]
                result=clock_set(t,getattr(a,'apply',False),journal=lambda entry:recorded.append(record_clock_correction(root,a.camera,entry)))
                result['recorded_with_update']=bool(recorded) and all(recorded)
                return result
            return clock_status(t)
        if a.command=='rtsp':
            action=getattr(a,'action','status')
            if action=='status':
                require(not (getattr(a,'apply',False) or getattr(a,'username',None) or getattr(a,'password_stdin',False)),
                        'Choose enable or rotate to change RTSP settings.')
                return rtsp(t,a.reveal,a.url_only)
            require(not (a.reveal or a.url_only),'Use RTSP status with --reveal to display saved credentials.')
            password=None
            if a.password_stdin:
                import sys
                require(a.apply and action in ('enable','rotate'),'--password-stdin requires enable/rotate with --apply.')
                password=sys.stdin.read(129)
                require(len(password)<=128,'RTSP password input is too long.')
                password=password.removesuffix('\n').removesuffix('\r')
            from rtsp_config import configure
            print('Selected camera: '+camera_label(t)+' ['+a.camera+'] at '+t['host'],flush=True)
            return configure(t,action,ssh,apply=a.apply,username=a.username,password=password)
        if a.command=='reboot':
            print('Selected camera: '+camera_label(t)+' ['+a.camera+'] at '+t['host'],flush=True)
            return reboot(t,a.apply)
        if a.command=='onvif':
            from onvif import configure
            return configure(t,a.action,ssh,rtsp,apply=a.apply,seconds=a.seconds,package=a.package)
        if a.command=='mic':
            from microphone import configure
            return configure(t,ssh,a.level,a.apply)
        if a.command=='ptz':
            from ptz import configure
            return configure(t,a.action,ssh,a.words,a.steps,a.apply,a.forget)
        if a.command=='motion':
            from motion import configure
            return configure(t,a.action,ssh,a.apply)
        if a.command=='osd':
            from osd import configure
            return configure(t,a.action,ssh,apply=a.apply,logo=a.logo)
        if a.command=='resolution':
            from resolution import configure
            return configure(t,a.action,ssh,apply=a.apply,kbps=a.bitrate,camera=a.camera)
        if a.command=='talk':
            from talk import configure
            return configure(t,a.action,ssh,apply=a.apply)
        if a.command=='pairing':
            from pairing import configure
            return configure(t,a.action,ssh,apply=a.apply)
        if a.command=='recording':
            from recording_status import configure
            return configure(t,a.action,ssh,a.apply,retention=getattr(a,'retention',None),clips=getattr(a,'clips',None))
        if a.command=='codec':
            from video_codec import configure
            return configure(t,a.action,ssh,a.apply)
        if a.command=='quality':
            from quality import configure
            return configure(t,a.action,ssh,a.apply,camera=a.camera)
        if a.command=='timing':
            from timing import configure
            return configure(t,a.action,ssh,a.apply)
        if a.command in ('network','updater','cloud'):
            if a.action!='status':
                print('Selected camera: '+camera_label(t)+' ['+a.camera+'] at '+t['host'],flush=True)
            result=network(t,a.action,a.apply,a.seconds) if a.command=='network' else (updater if a.command=='updater' else cloud)(t,a.action,a.apply)
            return {'camera':a.camera,'description':camera_label(t),**result}
        raise Stop('Unknown command.')
