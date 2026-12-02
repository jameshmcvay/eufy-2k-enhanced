"""Identity-checked SSH verification, post-bootstrap backups and trial control."""
import configparser
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time
from urllib.parse import quote
from common import HERE, DIAG, Stop, require, load, save, sha, run, firmware_target as session, ipv4, progress

def ssh(state,command,timeout=30,input=None):
    n=load(state/'network.json');host=ipv4(n['camera_ip'])
    key=state/'ssh_key';known=state/'known_hosts'
    require(key.exists() and not key.is_symlink() and not key.stat().st_mode&0o077,'Missing or unsafe SSH key.')
    require(not known.is_symlink(),'Refusing symlink known_hosts.')
    # First connection is TOFU over the selected LAN address. Authentication
    # additionally requires the private key embedded in this exact build.
    args=['ssh','-F','/dev/null','-p','2222','-i',key,'-o','IdentitiesOnly=yes','-o','BatchMode=yes',
      '-o','ConnectTimeout=5','-o','ServerAliveInterval=5','-o','StrictHostKeyChecking=accept-new',
      '-o','UserKnownHostsFile='+str(known),'-o','GlobalKnownHostsFile=/dev/null',
      'root@'+host,command]
    from ssh_errors import execute
    return execute(args,timeout=timeout,input=input)

def ini(text):
    p=configparser.ConfigParser(interpolation=None,strict=False);p.read_string(text);return p

def identity(state):
    target=session(state)
    data=ssh(state,'cat /param/dev_info/nv.ini').decode()
    cfg=ini(data)
    require(cfg.get('dev_info','indoor_sn',fallback='').strip()==target['station_sn'],'SSH peer is not the selected camera. No changes made.')
    # The vendor BusyBox has md5sum, not sha256sum. Full appfs SHA-256 is
    # independently verified on the host during verify().
    actual=ssh(state,'md5sum /system/bin/home_security').decode().split()[0]
    from control import STOCK_MD5
    require(actual in STOCK_MD5,'Installed executable is not a reviewed vendor base (2.3.2.4 or 2.3.2.6).')
    boot=ssh(state,'cat /proc/sys/kernel/random/boot_id').decode().strip()
    require(re.fullmatch(r'[0-9a-f-]{36}',boot),'Invalid boot identity.')
    return boot

def partitions(text):
    result=[]
    for line in text.splitlines():
        m=re.fullmatch(r'mtd(\d+): ([0-9a-fA-F]+) ([0-9a-fA-F]+) "([A-Za-z0-9_.-]+)"',line.strip())
        if m:result.append({'number':int(m[1]),'bytes':int(m[2],16),'erase_bytes':int(m[3],16),'name':m[4]})
    require(result and len({p['number'] for p in result})==len(result) and sum(p['bytes'] for p in result)<=128*1024*1024,'Unexpected flash layout.')
    bynum={p['number']:p for p in result}
    require(bynum.get(3,{}).get('bytes')==0xe00000 and bynum.get(1,{}).get('bytes')==0x280000,'Flash layout differs from the validated family.')
    return result

def backup(state,layout):
    folder=state/'post-bootstrap-backup';folder.mkdir(exist_ok=True,mode=0o700)
    previous=load(state/'backup.json') if (state/'backup.json').exists() else None
    if previous:
        require(previous['partitions']==layout and all((folder/e['file']).stat().st_size==e['bytes'] and sha(folder/e['file'])==e['sha256'] for e in previous['files']),'Saved backup mismatch.')
        return previous
    entries=[]
    from guide import active
    import contextlib
    with (progress(f'Backing up all {len(layout)} flash partitions to this Mac') if active() else contextlib.nullcontext()):
        for p in layout:
            number=p['number'];size=p['bytes'];dest=folder/f'mtd{number}.img'
            require(not dest.exists(),'Partial backup exists; inspect it before retrying.')
            if not active():print(f'Backing up flash partition {number} ({size} bytes)…',flush=True)
            blob=ssh(state,f'dd if=/dev/mtdblock{number} bs=65536 2>/dev/null',timeout=120)
            require(len(blob)==size,'Flash readback length mismatch.')
            # Writable partitions can change while running. This is a recovery
            # snapshot, not an atomic whole-device image; no filesystem is frozen.
            with dest.open('xb') as out:out.write(blob);out.flush();os.fsync(out.fileno())
            entries.append({'file':dest.name,'bytes':len(blob),'sha256':hashlib.sha256(blob).hexdigest()})
    report={'scope':'post-bootstrap recovery snapshot; writable partitions are not atomic',
            'contains_device_secrets':True,'partitions':layout,'files':entries}
    save(state/'backup.json',report);return report

def readback_mode(build):
    """Old saved sessions remain resumable; a declared reader must never fall back."""
    reader=build.get('flash_readback')
    components=build.get('components',{})
    require(isinstance(components,dict),'Invalid component identity for firmware readback.')
    if 'flash_readback' not in build:
        require('flash-readback' not in components,'Missing firmware readback helper identity.')
        return 'legacy-unpaced'
    require(isinstance(reader,dict) and type(reader.get('version')) is int and reader['version']==1,
            'Unsupported firmware readback helper version.')
    require(isinstance(reader.get('md5'),str) and re.fullmatch(r'[0-9a-f]{32}',reader['md5']) and
            isinstance(reader.get('sha256'),str) and re.fullmatch(r'[0-9a-f]{64}',reader['sha256']) and
            components.get('flash-readback')==reader['sha256'], 'Firmware readback helper identity mismatch.')
    return 'paced-v1'

def firmware_read_command(build,kind,reader_path=None):
    require(kind in ('appfs','kernel'),'Unsupported firmware readback partition.')
    number,size,legacy_timeout={'appfs':(3,0xe00000,120),'kernel':(1,0x280000,60)}[kind]
    if readback_mode(build)=='paced-v1':
        path=reader_path or '/system/streaming-v1/flash-readback'
        require(reader_path is None or (isinstance(reader_path,str) and
                re.fullmatch(r'/tmp/eufy-update-[0-9a-f]{16}/flash-readback',reader_path)),
                'Unsafe staged firmware readback helper path.')
        # The image receipt pins this immutable squashfs executable. BusyBox
        # offers MD5; the complete image is independently SHA-256 checked below.
        # Refusal, timeout or short output is terminal: never retry with fast dd.
        command=(f'set -eu; test -f {path}; test ! -L {path}; test -x {path}; '
                 f'test "$(md5sum {path})" = "{build["flash_readback"]["md5"]}  {path}"; '
                 f'exec {path} {kind}')
        return command,200,size
    else:
        require(reader_path is None,'Legacy firmware receipt cannot authorize a staged reader.')
        return f'dd if=/dev/mtdblock{number} bs=65536 2>/dev/null',legacy_timeout,size

def read_firmware_partition(state,build,kind):
    command,timeout,size=firmware_read_command(build,kind)
    with progress('Reading back the '+('firmware image' if kind=='appfs' else 'kernel')):
        blob=ssh(state,command,timeout=timeout)
    require(len(blob)==size,'Flash readback length mismatch.')
    return blob

def verify(state,backups=True):
    boot=identity(state);build=load(state/'build.json');target=session(state)
    layout=partitions(ssh(state,'cat /proc/mtd').decode())
    sensor=ssh(state,'cat /proc/jz/sinfo/info').decode().strip()
    require(any(re.search(r'\b'+name+r'\b',sensor) for name in ('sc3235','sc3335','sc3338')),'Sensor is not in the reviewed vendor family.')
    mode=readback_mode(build)
    from guide import say
    say('Verifying installed firmware with paced reads…' if mode=='paced-v1' else
        'Verifying installed firmware with the legacy reader…','· Reading the installed firmware back…')
    app=read_firmware_partition(state,build,'appfs')
    require(len(app)==0xe00000 and hashlib.sha256(app[:build['bytes']]).hexdigest()==build['sha256'],'Installed appfs readback differs from the built image.')
    kernel=read_firmware_partition(state,build,'kernel')
    expected=Path(build['kernel']).read_bytes()
    require(len(kernel)==0x280000 and kernel[:len(expected)]==expected,'Kernel readback differs from the unchanged vendor kernel.')
    ssh(state,'cd /system/streaming-v1 && md5sum -c manifest.md5')
    for path in ('/userdata/user_info/info.ini','/userdatabak/user_info/info_bak.ini'):
        config=ini(ssh(state,'cat '+path).decode())
        require(config.get('indoorusrinfo','domain',fallback='').strip()==target['cloud_domain'],'Original cloud domain has not been restored in both copies.')
    require(identity(state)==boot,'Camera rebooted during verification.')
    if backups:backup(state,layout)
    report={'schema':1,'boot_id':boot,'target_verified':True,'appfs_readback_verified':True,'kernel_readback_verified':True,'readback_mode':mode,
            'manifest_verified':True,'cloud_domain_restored':True,'sensor':sensor,'partitions':layout,'time':time.time(),
            'target_id_sha256':hashlib.sha256(target['station_sn'].encode()).hexdigest(),'image_sha256':build['sha256']}
    save(state/'verification.json',report)
    from guide import say
    say('Identity, firmware readbacks, component manifest, sensor family and cloud restoration verified.',
        '✓ Installed and read back: firmware, kernel, camera identity and Eufy\'s server address all check out.')
    return report

def wait_reboot(state,old,seconds=240):
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        try:
            new=identity(state)
            if new!=old:return new
        except (Stop,OSError):pass
        time.sleep(3)
    raise Stop('Reboot not verified. Leave power connected and inspect status; do not repeat an update automatically.')

def reboot(state, expected_boot=None):
    old=identity(state)
    if expected_boot is not None and old!=expected_boot:return old
    from rtsp_config import LOCK as RTSP_LOCK
    from motion import LOCK as MOTION_LOCK
    ssh(state,'test ! -e '+RTSP_LOCK+' && test ! -e '+MOTION_LOCK)
    require(ssh(state,'cat /userdata/user_info/ota_label')==bytes(4),'Native OTA is pending; reboot refused.')
    from recording_status import stop_for_restart
    save(state/'recording-stop.json',stop_for_restart(state,ssh))
    try:ssh(state,'test "$(cat /proc/sys/kernel/random/boot_id)" = '+old+' && sync && reboot',timeout=10)
    except Stop:pass # SSH may close as reboot begins; require a new boot ID below.
    return wait_reboot(state,old)

def audio_health(state):
    mode=ssh(state,'cat /tmp/eufy-streaming/audio-stream-mode 2>/dev/null || echo off').decode().strip()
    require(mode in ('off','plain48'),'Unsupported running audio mode for persistent health verification.')
    push=ssh(state,'pidof pushMuxer').decode().strip()
    require(push.isdecimal(),'RTSP service identity is ambiguous.')
    if mode=='plain48':
        ssh(state,'test -f /tmp/eufy-streaming/recording-persistent && test ! -e /tmp/eufy-streaming/recording-fallback')
        main=ssh(state,'pidof home_security').decode().strip()
        require(main.isdecimal(),'Camera service identity is ambiguous.')
        codec=ssh(state,'cat /tmp/eufy-streaming/video-codec 2>/dev/null || echo h264').decode().strip()
        require(codec in ('h264','h265'),'Unknown running video codec.')
        module='rtsp-hevc.so' if codec=='h265' else 'rtsp-lc48.so'
        ssh(state,'grep -q /system/streaming-v1/audio-dispatch48.so /proc/'+main+'/maps && grep -q /system/streaming-v1/'+module+' /proc/'+push+'/maps')
        from recording_status import unique_object
        build=load(state/'build.json')
        storage_wait=(type(build.get('recording_storage_wait_version')) is int
                      and build['recording_storage_wait_version']==1)
        # New images keep streaming while storage is absent. Require their
        # independent source-video counter; old images keep the stricter gate.
        def waiting(a):
            return storage_wait and a.get('recording_storage_state')==2
        def read():
            raw=ssh(state,'cat /tmp/eufy-audio48-status.json')
            require(len(raw)<=4096,'Audio diagnostics exceed their bound.')
            try:a=json.loads(raw,object_pairs_hook=unique_object)
            except (ValueError,TypeError):raise Stop('Incomplete or ambiguous high-rate audio diagnostics.') from None
            require(isinstance(a,dict),'Invalid high-rate audio diagnostics.')
            expected={'capture_rate':48000,'errors':0,'recording_error':0,'recording_worker_error':0,
                      'recording_attached':1,'recording_worker_state':2,'native_sd_blocked':1,
                      'recording_stop_requested':0,'recording_producers_stopped':0}
            if codec=='h265':expected['recording_codec']=2
            if build.get('storage_recovery_version')==1:
                expected.update(recording_worker_stalled=0,recording_storage_state=1)
            if storage_wait:
                expected.update(recording_worker_stalled=0,recording_storage_state=1)
                if waiting(a):
                    expected['recording_storage_state']=2
                    expected.pop('recording_worker_state')
                    require(type(a.get('recording_worker_state')) is int and a['recording_worker_state'] in (2,6)
                            and type(a.get('recorder_heartbeat_seen_ms')) is int and a['recorder_heartbeat_seen_ms']>0,
                            'Storage-wait recorder is not responsive.')
            require(isinstance(a,dict) and all(type(a.get(k)) is int and a[k]==v for k,v in expected.items()),
                    'High-rate audio or MP4 recorder health check failed.')
            positive=['frames','lc48_packets']
            if storage_wait:positive.append('recording_video_seen')
            if not waiting(a):positive.append('recording_video_frames')
            require(type(a.get('recording_video_frames')) is int and a['recording_video_frames']>=0
                    and all(type(a.get(k)) is int and a[k]>0 for k in positive),
                    'High-rate producer counters are missing.')
            return a
        audio=read();time.sleep(2);later=read()
        advancing=['frames','lc48_packets']
        if storage_wait:advancing.append('recording_video_seen')
        # A card can arrive or disappear between samples. Source media must
        # always advance; recorded frames must advance when both samples READY.
        if not waiting(audio) and not waiting(later):advancing.append('recording_video_frames')
        require(later['recording_video_frames']>=audio['recording_video_frames']
                and all(later[k]>audio[k] for k in advancing),
                'High-rate audio or recorder counters are not advancing.')
        require(ssh(state,'pidof home_security').decode().strip()==main,'Camera process restarted during audio verification.')
    else:
        fallback=ssh(state,'if test -e /tmp/eufy-streaming/recording-fallback; then echo fallback; else echo clear; fi').decode().strip()
        require(fallback=='clear','Recording is in fallback after an earlier failed start. Inspect recording status, then explicitly select the recording format and reboot before resuming verification; no update will be replayed.')
        audio=json.loads(ssh(state,'cat /tmp/eufy-rtsp-pcm-status.json'))
        require(all(audio.get(k)==0 for k in ('decode_errors','encode_errors','format_errors')) and audio.get('pcm_inputs',0)>0,'Audio health check failed.')
        ssh(state,'grep -q /tmp/eufy-rtsp-pcm-lc-v2.so /proc/'+push+'/maps')
        # The normal module publishes once per 128 30-ms PCM frames (~3.84s).
        # A two-second comparison can land inside a single publication period.
        for _ in range(5):
            time.sleep(2)
            later=json.loads(ssh(state,'cat /tmp/eufy-rtsp-pcm-status.json'))
            require(all(later.get(k)==0 for k in ('decode_errors','encode_errors','format_errors')),
                    'RTSP audio counters report a codec failure.')
            require(later.get('pcm_inputs',0)>=audio.get('pcm_inputs',0),'RTSP audio counters reset during verification.')
            if later.get('pcm_inputs',0)>audio.get('pcm_inputs',0):break
        else:raise Stop('RTSP audio counters are stale or failed.')
    require(ssh(state,'pidof pushMuxer').decode().strip()==push,'RTSP process restarted during audio verification.')
    return audio

def health(state,expected_status,*,expected_boot=None):
    # Observe the entire camera-side admission window (480s), including its
    # final progress checks. A host timeout must not outrun a legitimate boot.
    from ssh_errors import SSHFailure
    boot=identity(state)
    require(expected_boot is None or boot==expected_boot,
            'Camera boot changed since the saved verification checkpoint. Inspect startup; no operation was repeated.')
    deadline=time.monotonic()+600
    disconnected=None
    with ExitStack() as waiting:
        reporting=False
        while time.monotonic()<deadline:
            try:
                if disconnected is not None:
                    require(identity(state)==boot,
                            'Camera rebooted while startup verification was disconnected. Inspect startup before resuming.')
                status=ssh(state,'cat /tmp/eufy-streaming/status 2>/dev/null || true').decode().strip()
                if status==expected_status:break
                if not status:
                    # Older images can reject preparation without writing a status.
                    # A running native main with no prepared profile proves fallback;
                    # an absent main may simply be slow startup and must still wait.
                    fallback=ssh(state,'if test -d /tmp/eufy-streaming && test ! -e /tmp/eufy-streaming/prepared && pidof home_security >/dev/null; then printf stock-fallback; fi').decode().strip()
                    require(fallback!='stock-fallback','Boot profile did not start; the camera is running stock streaming. Inspect preparation before retrying.')
            except SSHFailure as error:
                if not error.retryable_read:raise
                if disconnected is None:
                    disconnected=time.monotonic()
                    from guide import say
                    say('Camera connection interrupted; checking for reconnection…','· Reconnecting to the camera…')
                if time.monotonic()-disconnected>=60:
                    raise Stop('Camera remains unreachable. Startup verification is incomplete; resume the saved session when its network is available. No update or reboot was repeated.') from None
                time.sleep(5)
                continue
            disconnected=None
            require(status not in ('initialization-unconfirmed','audio48-trial-unconfirmed','updater-guard-refused','launcher-refused-stock-fallback','prepare-refused-stock-fallback','previous-unconfirmed-boot','persistent-tuning-fallback'),'Boot profile did not start. Inspect its reported failure before retrying.')
            if not reporting:
                waiting.enter_context(progress('Waiting for camera streaming startup'))
                reporting=True
            time.sleep(5)
        else:raise Stop('Profile health checks have not completed; trial is unconfirmed.')
    build=load(state/'build.json')
    quality='detail'
    if build.get('quality_version')==1:
        quality=ssh(state,'cat /tmp/eufy-streaming/quality').decode().strip()
        require(quality in ('balanced','detail'),'Unknown running video profile.')
    suffix='-balanced' if quality=='balanced' else ''
    fps=running_frame_rate(state,build)
    if fps==20:suffix+='-fps20'
    jpeg_source2=None
    route=ssh(state,'if test -e /tmp/eufy-streaming/jpeg-source2 || test -L /tmp/eufy-streaming/jpeg-source2; then test -f /tmp/eufy-streaming/jpeg-source2 && test ! -L /tmp/eufy-streaming/jpeg-source2 && test "$(wc -c < /tmp/eufy-streaming/jpeg-source2)" -le 4 && cat /tmp/eufy-streaming/jpeg-source2; else echo stock; fi').decode().strip()
    require(route in ('stock','fs2'),'Unknown snapshot source trial.')
    if route=='fs2':
        jpeg_source2=json.loads(ssh(state,'/system/streaming-v1/camera-load jpeg-source2 $(pidof home_security)'))
        require(jpeg_source2.get('route')=='fs2' and jpeg_source2.get('initialized') is True
                and jpeg_source2.get('packet_metadata_seen') is True
                and jpeg_source2.get('width')==768 and jpeg_source2.get('height')==432,
                'Separate snapshot route has not passed initialization and packet checks.')
    profile=json.loads(ssh(state,'/system/streaming-v1/streaming-launch'+suffix+' inspect $(pidof home_security)'))
    policy=load(state/'updater-policy.json') if (state/'updater-policy.json').exists() else None
    if policy is not None:
        require(policy=={'schema':1,'configured':'disabled'},'Unknown installation updater policy.')
        require(profile.get('updater_blocked') is True,'Installation updater block is not active.')
        ssh(state,'test -f /data/eufy-control/updater-disabled && ! pidof upgrade >/dev/null')
    expected_words=build.get('profile_words')
    require(type(expected_words) is int and expected_words>0,'Build manifest lacks its runtime profile size.')
    require(profile.get('profile_matches') is True and profile.get('profile_words')==expected_words,'Runtime profile mismatch.')
    enc=json.loads(ssh(state,'/system/streaming-v1/streaming-boot-state'+suffix+' inspect $(pidof home_security)'))
    from quality import PROFILES
    audio=audio_health(state)
    expected_audio_format=1 if audio.get('capture_rate')==48000 else 0
    expected_home=list(PROFILES[quality]);expected_home[2]=fps
    width,height,kbps=running_rtsp_size(state)
    expected_encoder={'video_ready':True,'channel0':[width,height,fps,kbps],
                      'channel1':expected_home,'nas_active':1,'audio_format':expected_audio_format}
    observed_encoder={key:enc.get(key) for key in expected_encoder}
    require(enc.get('video_ready') is True and enc.get('channel0')==expected_encoder['channel0'] and enc.get('channel1')==expected_home
            and enc.get('nas_active')==1 and enc.get('audio_format')==expected_audio_format,
            'Encoder/RTSP settings do not match the profile. '
            'Observed: '+json.dumps(observed_encoder,sort_keys=True)+'. '
            'Expected: '+json.dumps(expected_encoder,sort_keys=True)+'.')
    require(identity(state)==boot,'Camera rebooted during health checks.')
    return {'boot_id':boot,'status':status,'quality':quality,'frame_rate':fps,'jpeg_source2':jpeg_source2,'profile':profile,'encoder':enc,'audio':audio,'time':time.time()}

def running_rtsp_size(state):
    """RTSP/SD width, height and kbps the gate applied at this boot; 1080p on images without the setting."""
    from resolution import size
    return size(ssh(state,'if test -e /tmp/eufy-streaming/rtsp-resolution || test -L /tmp/eufy-streaming/rtsp-resolution; then test -f /tmp/eufy-streaming/rtsp-resolution && test ! -L /tmp/eufy-streaming/rtsp-resolution && cat /tmp/eufy-streaming/rtsp-resolution; else echo 1080p; fi').decode().strip())

def running_frame_rate(state,build):
    rate=ssh(state,'if test -e /tmp/eufy-streaming/frame-rate || test -L /tmp/eufy-streaming/frame-rate; then test -f /tmp/eufy-streaming/frame-rate && test ! -L /tmp/eufy-streaming/frame-rate && test "$(wc -c < /tmp/eufy-streaming/frame-rate)" -le 3 && cat /tmp/eufy-streaming/frame-rate; else echo 25; fi').decode().strip()
    require(rate in ('20','25'),'Unknown running frame-rate profile.')
    return int(rate)

def rtsp_check(state, seconds=90):
    require(seconds in (30,90),'Unsupported playback check duration.')
    boot=identity(state);n=load(state/'network.json');build=load(state/'build.json')
    expected_fps=running_frame_rate(state,build)
    cfg=ini(ssh(state,'cat /userdata/user_info/record.ini').decode())
    require(cfg.get('recordinfo','nas_enable',fallback='')=='1','Local RTSP configuration is not enabled; resume the installer preparation before the streaming trial.')
    mode=cfg.get('recordinfo','nas_auth_mode',fallback='')
    require(mode in ('0','1','2'),'Unrecognized native RTSP authentication mode.')
    auth='';user=password=None
    if mode!='0':
        user=cfg.get('recordinfo','nas_auth_user',fallback='');password=cfg.get('recordinfo','nas_auth_passwd',fallback='')
        require(user and password,'RTSP credentials are incomplete in the native configuration.')
        auth=quote(user,safe='')+':'+quote(password,safe='')+'@'
    url='rtsp://'+auth+ipv4(n['camera_ip'])+':554/live0'
    env=dict(os.environ,EUFY_CAMERA_HOST=n['camera_ip'],EUFY_ALLOW_UNAUTHENTICATED_RTSP='1' if mode=='0' else '0')
    # Encoder admission can precede publication of /live0. Only metadata
    # readiness is retried; SETUP/PLAY and the full decode still get one check.
    from rtsp_readiness import wait_ready, ReadinessError
    try:
        with progress('Waiting for RTSP to become ready'):
            readiness=wait_ready(n['camera_ip'],user,password)
    except ReadinessError as e:
        save(state/'rtsp-readiness.json',{'boot_id':boot,**e.evidence})
        raise
    save(state/'rtsp-readiness.json',{'boot_id':boot,**readiness})
    require(identity(state)==boot,'Camera rebooted while waiting for RTSP; playback check was not started.')
    from guide import say
    say(f'Checking RTSP video/audio for {seconds} seconds; no media is saved…',f'· Checking RTSP video and sound for {seconds} s; nothing is saved…')
    # Measure dimensions and decode in one connection. The native server may
    # still be tearing down a short probe when an immediate second client joins.
    output=run(['node',DIAG/'rtsp_decode_watch.js',str(seconds)],input=url.encode(),env=env,timeout=seconds+20)
    rows=[json.loads(line) for line in output.splitlines()]
    final=next((r for r in reversed(rows) if r.get('event')=='finished'),{})
    require(final.get('video_width')==1920 and final.get('video_height')==1080,'RTSP is not 1080p.')
    frames,elapsed=final.get('video_frames'),final.get('elapsed_seconds')
    require(type(frames) is int and frames>0 and type(elapsed) in (int,float) and elapsed>=seconds,
            'RTSP measurement window is incomplete.')
    delivered_fps=frames/elapsed
    require(final.get('passed') is True and expected_fps*.92<delivered_fps<=expected_fps*1.08,
            'RTSP decode or delivered frame-rate check failed for the running profile.')
    require(running_frame_rate(state,build)==expected_fps,'Frame-rate profile changed during RTSP playback.')
    require(identity(state)==boot,'Camera rebooted during RTSP playback.')
    save(state/'rtsp.json',{'boot_id':boot,'time':time.time(),'decode':final,'readiness':readiness,'footage_saved':False,
                          'expected_fps':expected_fps,'delivered_fps':delivered_fps,
                          'frame_rate_scope':'Average decoded frames per wall second; not proof of even cadence or long-term continuity.'})
    from guide import say
    say('RTSP video, audio, resolution and delivered frame rate passed.','✓ RTSP video and sound look right.')

def homekit_paired(state):
    resume=ini(ssh(state,'cat /userdata/user_info/homekit_resume.ini').decode())
    count=resume.get('resumeinfo','setup_paired_cnt',fallback='0')
    return count.isdecimal() and 0<int(count)<1024

def prepare_local_rtsp(state):
    """Pair first: native HomeKit pairing can disable saved and running NAS."""
    require(homekit_paired(state),
            'Add this camera in Apple Home using its HomeKit code, then resume. Streaming has not been enabled yet.')
    from rtsp_config import configure
    def transport(_target,command,*,input=None,timeout=30,binary=False):
        raw=ssh(state,command,timeout=timeout,input=input)
        return raw if binary else raw.decode()
    result=configure({},'enable',transport,apply=True)
    save(state/'rtsp-configuration.json',result)
    from motion import configure as configure_motion
    motion_result=configure_motion({},'enable',transport,apply=True)
    save(state/'motion-configuration.json',motion_result)
    print('Basic motion detection prepared locally for HomeKit recording.',flush=True)
    print('Authenticated RTSP configured locally. Existing credentials were preserved when available.',flush=True)

def continue_trial(state,record,seconds):
    boot=record['old_boot_id']
    require(re.fullmatch(r'[0-9a-f-]{36}',boot),'Invalid trial boot identity.')
    if identity(state)==boot:
        if record.get('phase')=='streaming_trial_prepared':
            require(ssh(state,'cat /userdata/user_info/ota_label')==bytes(4),'Native OTA is pending; trial refused.')
            save(state/'updater-policy.json',{'schema':1,'configured':'disabled'})
            ssh(state,'''set -eu
test "$(cat /proc/sys/kernel/random/boot_id)" = @BOOT@
test ! -L /data/eufy-streaming
mkdir -p /data/eufy-streaming
chmod 700 /data/eufy-streaming
test ! -e /data/eufy-streaming/boot-pending
test ! -L /data/eufy-streaming/boot-pending
test ! -L /data/eufy-streaming/enabled
test ! -L /data/eufy-streaming/trial
test ! -L /data/eufy-streaming/disabled
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
test ! -e /userdata/user_info/.eufy-motion-lock
case "$(cat /system/streaming-v1/control-version)" in 1|2) ;; *) exit 1;; esac
test -x /system/streaming-v1/updater.sh
test -x /system/streaming-v1/rtsp-watch.sh
test ! -L /data/eufy-control
mkdir -p /data/eufy-control
test ! -L /data/eufy-control/updater-disabled
if test -e /data/eufy-control/updater-disabled; then test -f /data/eufy-control/updater-disabled; fi
touch /data/eufy-control/updater-disabled
rm -f /data/eufy-streaming/disabled
touch /data/eufy-streaming/enabled /data/eufy-streaming/trial
sync
'''.replace('@BOOT@',boot))
            record={**record,'phase':'trial_reboot_requested'}
            save(state/'state.json',record)
        ssh(state,'test -f /data/eufy-streaming/enabled && test -f /data/eufy-streaming/trial && test ! -e /data/eufy-streaming/disabled')
        reboot(state,expected_boot=boot)
    require(identity(state)!=boot,'Trial reboot is not verified; leave power connected and resume after startup.')
    result=health(state,'ready-for-playback-verification');save(state/'trial.json',result)
    rtsp_check(state,seconds)
    save(state/'state.json',{'schema':1,'phase':'awaiting_playback','boot_id':result['boot_id']})
    from guide import say
    say('Streaming checks passed. Finalizing startup verification.' if seconds==30 else
        'Trial running. Check Home live video/audio and a NEW HSV clip. Until confirmed, the next reboot selects stock streaming.',
        '✓ Streaming works. Now one ordinary restart to check it comes back by itself.' if seconds==30 else None)

def trial(state, seconds=90):
    record=load(state/'state.json')
    if record.get('phase') in ('streaming_trial_prepared','trial_reboot_requested'):
        continue_trial(state,record,seconds);return
    v=verify(state)
    require((state/'backup.json').exists(),'Verified recovery snapshots required.')
    prepare_local_rtsp(state)
    print('Vendor automatic updates will be blocked after the installation reboot.',flush=True)
    require(ssh(state,'test ! -e /data/eufy-streaming/boot-pending && test ! -e /data/eufy-streaming/trial && echo clean').decode().strip()=='clean',
            'Previous trial remains pending. Confirm or roll it back first.')
    record={'schema':1,'phase':'streaming_trial_prepared','old_boot_id':v['boot_id']}
    save(state/'state.json',record)
    continue_trial(state,record,seconds)

def finish_confirmation(state,record,seconds):
    require(identity(state)!=record['old_boot_id'],'Normal reboot is not verified. Leave power connected and resume after startup; no reboot or flash was repeated.')
    result=health(state,'confirmed');rtsp_check(state,seconds)
    ssh(state,'test ! -e /data/eufy-streaming/boot-pending && test ! -e /data/eufy-streaming/trial')
    result['owner_playback_verified']=record.get('owner_playback_verified') is True
    save(state/'confirmed.json',result)
    save(state/'state.json',{'schema':1,'phase':'confirmed','boot_id':result['boot_id'],
                            'owner_playback_verified':result['owner_playback_verified']})
    from guide import say
    say('Streaming startup verified after reboot. SSH recovery remains available.','✓ It came back by itself after the restart.')

def continue_confirmation(state,record,seconds):
    require(record.get('owner_playback_verified') is True or record.get('automated_streaming_verified') is True,
            'Prior streaming validation is missing; confirmation refused.')
    if record.get('phase')=='streaming_confirmation_prepared' and identity(state)==record['old_boot_id']:
        boot=record['old_boot_id']
        require(re.fullmatch(r'[0-9a-f-]{36}',boot),'Invalid confirmation boot identity.')
        status=ssh(state,'cat /tmp/eufy-streaming/status').decode().strip()
        require(status in ('ready-for-playback-verification','confirmed'),'Streaming is no longer ready; confirmation refused.')
        require(health(state,status)['boot_id']==boot,'Camera restarted during confirmation.')
        require(ssh(state,'cat /userdata/user_info/ota_label')==bytes(4),'Native OTA is pending; confirmation refused.')
        # A durable host checkpoint precedes these idempotent marker changes.
        # Resume tolerates either marker already removed, only on the same boot.
        ssh(state,'''set -eu
test "$(cat /proc/sys/kernel/random/boot_id)" = @BOOT@
test ! -L /data/eufy-streaming
test -f /data/eufy-streaming/enabled
test ! -e /data/eufy-streaming/disabled
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
test ! -e /userdata/user_info/.eufy-motion-lock
test ! -L /data/eufy-streaming/trial
test ! -L /data/eufy-streaming/boot-pending
if test -e /data/eufy-streaming/boot-pending; then
 test "$(cat /data/eufy-streaming/boot-pending)" = @BOOT@
fi
rm -f /data/eufy-streaming/trial /data/eufy-streaming/boot-pending
sync
'''.replace('@BOOT@',boot))
        record={**record,'phase':'normal_reboot_test_requested'}
        save(state/'state.json',record)
    if record.get('phase')=='normal_reboot_test_requested' and identity(state)==record['old_boot_id']:
        # Retry only an ordinary reboot still bound to this exact old boot.
        # The remote command checks that identity again before rebooting.
        ssh(state,'test ! -e /data/eufy-streaming/boot-pending && test ! -e /data/eufy-streaming/trial')
        reboot(state,expected_boot=record['old_boot_id'])
    finish_confirmation(state,record,seconds)

def confirm(state, playback_verified=True, seconds=90):
    record=load(state/'state.json')
    if record.get('phase') in ('streaming_confirmation_prepared','normal_reboot_test_requested'):
        continue_confirmation(state,record,seconds);return
    previous=load(state/'trial.json');current=health(state,'ready-for-playback-verification')
    require(current['boot_id']==previous['boot_id'],'Camera rebooted since the playback trial; repeat trial verification.')
    rtsp=load(state/'rtsp.json')
    require(rtsp.get('boot_id')==current['boot_id'] and rtsp.get('decode',{}).get('passed') is True,
            'RTSP playback has not passed on this trial boot.')
    require(rtsp.get('expected_fps',25)==current.get('frame_rate',25),
            'RTSP playback was checked at a different frame rate; repeat the playback check.')
    pending=ssh(state,'cat /data/eufy-streaming/boot-pending').decode().strip()
    require(pending==current['boot_id'],'Pending marker does not belong to this trial boot.')
    record={'schema':1,'phase':'streaming_confirmation_prepared',
            'owner_playback_verified':playback_verified is True,'automated_streaming_verified':True,
            'old_boot_id':current['boot_id']}
    save(state/'state.json',record)
    continue_confirmation(state,record,seconds)

def rollback(state):
    identity(state)
    ssh(state,'test ! -L /data/eufy-streaming && mkdir -p /data/eufy-streaming && touch /data/eufy-streaming/disabled && sync')
    reboot(state)
    # The inspector returns 4 for a recognized stock/non-profile image. Parse
    # its explicit stock flag; other exits remain errors and retain rollback flags.
    result=json.loads(ssh(state,'/system/streaming-v1/streaming-launch inspect $(pidof home_security); code=$?; test "$code" = 0 -o "$code" = 4'))
    require(result.get('stock') is True,'Stock fallback not verified.')
    ssh(state,'test -f /data/eufy-streaming/disabled && rm -f /data/eufy-streaming/trial /data/eufy-streaming/boot-pending && sync')
    save(state/'state.json',{'schema':1,'phase':'stock_streaming','ssh_retained':True})
    print('Stock streaming verified. Installer SSH and recovery files remain available; this is not a factory firmware reflash.')
