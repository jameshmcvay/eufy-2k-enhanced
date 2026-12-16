"""Optional ONVIF status, bounded trials and persistent package controls."""
import hashlib
import io
import ipaddress
import json
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile
from common import HERE, ROOT, Stop, require, progress, save
import onvif_build


def validate(action,apply,seconds):
    require(action in ('status','prepare','trial','enable','disable','refresh'),'Unknown ONVIF action.')
    require(type(seconds) is int and 10<=seconds<=600,'ONVIF trial duration must be 10–600 seconds.')
    require(not apply or action in ('trial','enable','disable','refresh'),'Use --apply with trial, enable, disable or refresh.')


def verified_package(output):
    output=Path(output);manifest=output/'manifest.json'
    require(manifest.is_file() and not manifest.is_symlink(),'ONVIF package manifest is missing.')
    record=json.loads(manifest.read_text())
    require(record.get('schema')==1 and record.get('local_sources')==onvif_build.local_sources(),
            'ONVIF package is stale; run onvif prepare again.')
    package=output/'package';require(package.is_dir() and not package.is_symlink(),'Invalid ONVIF package directory.')
    files=record.get('files');require(isinstance(files,dict) and 1<=len(files)<=300,'Invalid ONVIF package manifest.')
    actual={str(p.relative_to(package)) for p in package.rglob('*') if not p.is_dir()}
    require(actual==set(files),'Unexpected or missing ONVIF package files.')
    total=0
    for name,digest in files.items():
        require(re.fullmatch(r'[A-Za-z0-9_./-]+',name) and not name.startswith('/') and '..' not in Path(name).parts,
                'Unsafe ONVIF package path.')
        path=package/name
        require(path.is_file() and not path.is_symlink() and all(not p.is_symlink() for p in path.parents if p!=output.parent),
                'Unsafe ONVIF package file.')
        require(hashlib.sha256(path.read_bytes()).hexdigest()==digest,'ONVIF package checksum mismatch.')
        total+=path.stat().st_size
    require(total==record.get('total_file_bytes') and total<2*1024*1024,'Invalid or oversized ONVIF package.')
    for name in ('onvif-trial','onvif-http','motion-event-source','onvif_notify_server','onvif_simple_server','wsd_simple_server'):
        require(name in files,'Missing ONVIF service component.')
    return package,record


def cached_package():
    """The prepared package if it still matches this toolkit's sources, else None."""
    from build import cache_dir
    try:
        path=Path(json.loads((cache_dir()/'onvif-package.json').read_text())['output']);verified_package(path)
        return path
    except (Stop,ValueError,KeyError,OSError):return None


def prepare():
    from build import cache_dir,SOURCES,extract_archive
    from common import download
    import shutil
    cache=cache_dir();index=cache/'onvif-package.json'
    path=cached_package()
    if path is not None:return path
    import host
    require(shutil.which('cmake'),'ONVIF preparation requires CMake ('+('run windows\\setup.cmd' if host.WINDOWS else 'brew install cmake')+').')
    archive=host.zig_source()[0];url,size,digest=SOURCES[archive]
    download(url,cache/archive,digest,size)
    folder=Path(tempfile.mkdtemp(prefix='onvif-',dir=cache));output=folder/'build'
    extract_archive(cache/archive,folder);zig=host.zig_path(folder)
    log=folder/'build.log'
    with progress('Preparing optional ONVIF services'),log.open('wb') as out:
        result=subprocess.run([sys.executable,str(HERE/'onvif_build.py'),'--output',str(output),
                               '--cache',str(cache/'onvif-sources'),'--zig',str(zig)],stdout=out,stderr=subprocess.STDOUT)
    require(result.returncode==0,'ONVIF build failed; diagnostics: '+str(log))
    verified_package(output);save(index,{'output':str(output)})
    return output


def interface(text,host):
    current=None;matches=[]
    for line in text.splitlines():
        m=re.match(r'^\d+:\s+([^: ]+)',line)
        if m:current=m[1].split('@')[0]
        m=re.search(r'\binet\s+(\d+\.\d+\.\d+\.\d+)/',line)
        if m and m[1]==host and current:matches.append(current)
    require(len(matches)==1 and re.fullmatch(r'[a-zA-Z0-9_.-]{1,15}',matches[0]),'Cannot identify the camera LAN interface.')
    return matches[0]


def running_codec(target,ssh):
    value=ssh(target,'''set -eu
if test -e /system/streaming-v1/video-codec-version; then
 test ! -L /tmp/eufy-streaming/video-codec
 cat /tmp/eufy-streaming/video-codec
else echo h264; fi
''').strip()
    require(value in ('h264','h265'),'Running video codec is unknown; ONVIF metadata cannot be prepared.')
    return value


def running_audio_profile(target,ssh):
    mode=ssh(target,'''set -eu
test ! -L /tmp/eufy-streaming/audio-stream-mode
if test -e /tmp/eufy-streaming/audio-stream-mode; then cat /tmp/eufy-streaming/audio-stream-mode; else echo lc16; fi
''').strip()
    require(mode in ('lc16','stream48','record48','plain48'),'Running audio profile is unknown; ONVIF metadata cannot be prepared.')
    return 'lc16' if mode=='lc16' else 'lc48'


def running_frame_rate(target,ssh):
    value=ssh(target,'''set -eu
if test -e /tmp/eufy-streaming/frame-rate || test -L /tmp/eufy-streaming/frame-rate; then
 test -f /tmp/eufy-streaming/frame-rate && test ! -L /tmp/eufy-streaming/frame-rate
 test "$(wc -c < /tmp/eufy-streaming/frame-rate)" -le 3
 test "$(cat /tmp/eufy-streaming/frame-rate)" = 20
 echo 20
else echo 25; fi
''').strip()
    require(value in ('20','25'),'Running frame rate is unknown; ONVIF metadata cannot be prepared.')
    return int(value)


def running_resolution(target,ssh):
    value=ssh(target,'''if test -e /tmp/eufy-streaming/rtsp-resolution || test -L /tmp/eufy-streaming/rtsp-resolution; then
 test -f /tmp/eufy-streaming/rtsp-resolution && test ! -L /tmp/eufy-streaming/rtsp-resolution && cat /tmp/eufy-streaming/rtsp-resolution
else echo 1080p; fi''').strip()
    from resolution import size
    size(value)
    return value


def configuration(model,iface,user,password,codec='h264',audio_profile='lc16',frame_rate=25,resolution='1080p'):
    require(codec in ('h264','h265'),'Unsupported ONVIF video codec.')
    require(audio_profile in ('lc16','lc48'),'Unsupported ONVIF audio profile.')
    require(type(frame_rate) is int and frame_rate in (20,25),'Unsupported ONVIF frame rate.')
    from resolution import size
    width,height,bitrate=size(resolution)
    require(model in ('T8400P','T8410P'),'Unsupported ONVIF camera model.')
    require(re.fullmatch(r'[a-zA-Z0-9_.-]{1,15}',iface),'Invalid ONVIF interface.')
    require(re.fullmatch(r'[A-Za-z0-9_]{1,16}',user) and re.fullmatch(r'[A-Za-z0-9]{8,16}',password),
            'RTSP credentials need toolkit-compatible characters. Rotate them with eufyctl rtsp before this trial.')
    return f'''model={model}
manufacturer=Eufy local toolkit
firmware_ver=experimental
hardware_id={model}
serial_num=local
ifs={iface}
port=8899
user={user}
password={password}
adv_enable_media2=1
eufy_audio_profile={audio_profile}
adv_fault_if_unknown=1
adv_fault_if_set=1
name=Profile_0
width={width}
height={height}
url=rtsp://%s:554/live0
type={codec.upper()}
bitrate={bitrate}
framerate={frame_rate}
audio_encoder=AAC
audio_decoder=NONE
ptz=0
events=1
topic=tns1:VideoSource/MotionAlarm
source_name=Source
source_type=tt:ReferenceToken
source_value=VideoSourceToken
input_file=/tmp/eufy-onvif/motion
'''


def configure(target,action,ssh,rtsp,*,apply=False,seconds=300,package=None):
    validate(action,apply,seconds)
    if action in ('enable','disable'):
        from onvif_persistent import configure as persistent
        return persistent(target,action,ssh,rtsp,apply,package)
    if action=='refresh':
        from onvif_persistent import refresh
        return refresh(target,ssh,rtsp,apply,package)
    if action=='status':
        state=ssh(target,'''if test ! -e /tmp/eufy-onvif; then echo stopped;
elif test -L /tmp/eufy-onvif; then echo stale;
else p=$(cat /tmp/eufy-onvif/supervisor.pid 2>/dev/null || :);
 case "$p" in ''|*[!0-9]*) echo stale;;
 *) case "$(readlink /proc/$p/exe 2>/dev/null)" in /tmp/eufy-onvif-package.*/package/onvif-trial|/data/eufy-onvif/package/onvif-trial) cat /tmp/eufy-onvif/status;; *) echo stale;; esac;; esac; fi
if test -f /data/eufy-onvif/enabled; then echo enabled; else echo disabled; fi
if test -d /tmp/eufy-onvif-service; then
 p=$(cat /tmp/eufy-onvif-service/pid 2>/dev/null || :)
 case "$p" in ''|*[!0-9]*) echo stale;;
 *) if test "$(awk '{sub(/^.*\\) /, ""); print $20}' /proc/$p/stat 2>/dev/null)" = "$(cat /tmp/eufy-onvif-service/start 2>/dev/null)" && kill -0 "$p" 2>/dev/null; then
 cat /tmp/eufy-onvif-service/status; else echo stale; fi;; esac
else echo stopped; fi
printf 'hook='; cat /system/streaming-v1/onvif-version 2>/dev/null || echo absent
printf 'package_id='; cat /data/eufy-onvif/package-id 2>/dev/null || echo absent
if test -f /tmp/eufy-onvif-service/config && test ! -L /tmp/eufy-onvif-service/config; then
 awk '/^(type|eufy_audio_profile|adv_enable_media2|framerate)=/ {print "advertised_" $0}' /tmp/eufy-onvif-service/config
fi
printf 'running_codec='
if test -e /system/streaming-v1/video-codec-version; then cat /tmp/eufy-streaming/video-codec 2>/dev/null || echo unknown; else echo h264; fi
printf 'running_audio='; cat /tmp/eufy-streaming/audio-stream-mode 2>/dev/null || echo lc16
printf 'running_frame_rate='
if test -e /tmp/eufy-streaming/frame-rate || test -L /tmp/eufy-streaming/frame-rate; then
 if test -f /tmp/eufy-streaming/frame-rate && test ! -L /tmp/eufy-streaming/frame-rate &&
    test "$(wc -c < /tmp/eufy-streaming/frame-rate)" -le 3 && test "$(cat /tmp/eufy-streaming/frame-rate)" = 20; then
  echo 20
 else echo unknown; fi
else echo 25; fi
''').strip().splitlines()
        metadata={}
        for row in state[4:]:
            if '=' in row:
                key,value=row.split('=',1)
                metadata[key]=value if key not in metadata else 'unknown'
        advertised=metadata.get('advertised_type','').lower()
        advertised=advertised if advertised in ('h264','h265') else None
        running=metadata.get('running_codec')
        running=running if running in ('h264','h265') else None
        audio=metadata.get('advertised_eufy_audio_profile')
        audio=audio if audio in ('lc16','lc48') else None
        audio_mode=metadata.get('running_audio')
        running_audio='lc48' if audio_mode in ('plain48','record48','stream48') else 'lc16' if audio_mode=='lc16' else None
        rates=[int(metadata[key]) if metadata.get(key) in ('20','25') else None for key in ('advertised_framerate','running_frame_rate')]
        enabled=len(state)>1 and state[1]=='enabled'
        installed=metadata.get('package_id','')
        installed=installed if re.fullmatch(r'[0-9a-f]{64}',installed) else None
        current=None
        if enabled and installed:
            from onvif_persistent import toolkit_id
            expected=toolkit_id(target.get('model'))
            current=None if expected is None else expected==installed
        service=state[2] if len(state)>2 else 'stopped'
        supported=len(state)>3 and state[3]=='hook=1'
        state=state[0] if state else 'unknown'
        require(state in ('starting','running','stopping','stopped','stale'),'Unknown ONVIF trial state.')
        return {'state':state,'experimental':True,'persistent':enabled,'service':service,'boot_hook_available':supported,
                'url':f"http://{target['host']}:8899/onvif/device_service",'video_source_token':'VideoSourceToken',
                'advertised_video_codec':advertised,'running_video_codec':running,
                'video_metadata_matches':advertised==running if state=='running' and advertised and running else None,
                'advertised_audio_profile':audio,'running_audio_profile':running_audio,
                'audio_metadata_matches':audio==running_audio if state=='running' and audio and running_audio else None,
                'advertised_frame_rate':rates[0],'running_frame_rate':rates[1],
                'frame_rate_metadata_matches':rates[0]==rates[1] if state=='running' and all(rates) else None,
                'media2_advertised':metadata.get('advertised_adv_enable_media2')=='1',
                'package_id':installed,'package_current':current,
                'credentials':'same as authenticated RTSP','camera_changes':False,'recorder_compatibility_verified':False}
    require(action=='trial','Prepare is a local operation.')
    host=target['host'];ip=ipaddress.ip_address(host)
    require(any(ip in net for net in map(ipaddress.ip_network,('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16'))),
            'ONVIF trials require a private LAN IPv4 address.')
    plan={'experimental':True,'persistent':False,'seconds':seconds,'url':f'http://{host}:8899/onvif/device_service',
          'credentials':'same as authenticated RTSP','camera_changes':False,'recorder_compatibility_verified':False}
    if not apply:return plan
    require(configure(target,'status',ssh,rtsp)['state']=='stopped','An ONVIF trial is already running or left unverified state; inspect onvif status first.')
    require(ssh(target,'cat /userdata/user_info/ota_label')=='\x00'*4,'An update is pending; ONVIF trial refused.')
    from motion import status as motion_status
    motion=motion_status(target,ssh)
    require(motion['runtime']['enabled'] and not motion['unfinished_transaction'],'Enable basic motion detection before the ONVIF trial.')
    credentials=rtsp(target,True)
    require(credentials['enabled'] and credentials['authentication'],'Enable authenticated RTSP before the ONVIF trial.')
    iface=interface(ssh(target,'ip -4 addr show'),host)
    config=configuration(target['model'],iface,credentials['username'],credentials['password'],running_codec(target,ssh),running_audio_profile(target,ssh),running_frame_rate(target,ssh),
                         running_resolution(target,ssh))
    package,record=verified_package(package if package else prepare())
    buf=io.BytesIO()
    with tarfile.open(fileobj=buf,mode='w') as archive:
        for name in record['files']:
            path=package/name;info=tarfile.TarInfo('package/'+name);data=path.read_bytes();info.size=len(data)
            info.mode=0o700 if '/' not in name and name in ('onvif-trial','onvif-http','motion-event-source','onvif_simple_server','onvif_notify_server','wsd_simple_server') else 0o600
            archive.addfile(info,io.BytesIO(data))
        hashes=''.join(hashlib.md5((package/name).read_bytes()).hexdigest()+'  '+name+'\n' for name in record['files']).encode()
        info=tarfile.TarInfo('package/manifest.md5');info.size=len(hashes);info.mode=0o600;archive.addfile(info,io.BytesIO(hashes))
        data=config.encode();info=tarfile.TarInfo('config.conf');info.size=len(data);info.mode=0o600;archive.addfile(info,io.BytesIO(data))
    # Manifest generated from verified local files; no credentials in commands.
    script='''set -eu
umask 077
test ! -e /tmp/eufy-onvif && test ! -L /tmp/eufy-onvif
dir=$(mktemp -d /tmp/eufy-onvif-package.XXXXXX)
child=
cleanup() {
 if test -n "$child"; then kill "$child" 2>/dev/null || :; wait "$child" 2>/dev/null || :; fi
 rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 130' HUP INT TERM
/bin/busybox tar -xf - -C "$dir"
(cd "$dir/package" && md5sum -c manifest.md5 >/dev/null)
p=$(pidof home_security); case "$p" in ''|*[!0-9]*) exit 1;; esac
cd "$dir/package"
./onvif-trial @HOST@ @INTERFACE@ 8899 @SECONDS@ "$dir/config.conf" "$p" &
child=$!
code=0
wait "$child" || code=$?
child=
test ! -e /tmp/eufy-onvif
printf '{"supervisor_exit":%s}\\n' "$code"
'''.replace('@HOST@',host).replace('@INTERFACE@',iface).replace('@SECONDS@',str(seconds))
    print('Starting a '+str(seconds)+'-second ONVIF trial at '+plan['url']+'. It stops automatically; use your RTSP credentials.',flush=True)
    with progress('ONVIF trial'):
        raw=ssh(target,script,input=buf.getvalue(),timeout=seconds+45)
    rows=[json.loads(line) for line in raw.splitlines() if line.strip()]
    result=next((r for r in rows if 'trial_stopped' in r),{})
    component=result.get('failed_component')
    names={0:'event service',1:'motion source',2:'HTTP service',3:'discovery service'}
    require(result.get('trial_stopped') is True and result.get('component_failure') is False and rows[-1].get('supervisor_exit')==0,
            'ONVIF '+names.get(component,'trial')+' stopped unexpectedly. Inspect ONVIF status; no camera settings were changed.')
    return {**plan,'camera_changes':True,'trial_stopped':True,'firmware_written':False,'camera_settings_changed':False}
