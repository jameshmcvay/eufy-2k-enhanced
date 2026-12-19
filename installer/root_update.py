"""Owner-operated update of an enrolled, already-rooted camera via native OTA.

No Bluetooth, cloud login or raw flash writes. Offline preparation builds files;
confirmed updates drain recording before bulk storage work. A durable
one-attempt journal precedes watchdog handoff and OTA dispatch.
"""
import hashlib,json,os,re,secrets,shutil,signal,time
from pathlib import Path
from common import HERE,DIAG,Stop,require,load,save,sha,private_dir,new_state,session,firmware_target,lock,progress,neighbour_hardware_address
import control,device
import update_cleanup

UPGRADE_SHA='8ba91ac9ffb0ef82bba382c3fd0008bda147b3692fd5d81a7c47a9d8ec03333d'

# Exact vendor kernels a camera may be running before an update: the 2.3.2.4 and
# 2.3.2.6 bases (sha256 of the uImage, its length). Moving between bases replaces one with the other.
VENDOR_KERNELS={'c9fba652136d18b25c86c6aae710d2f01777259259af453657ea4be694de2183':1943300,
                '81fb23e0a1d4565d4a00839741f00a1c5220e09548b901a28850f5441e8a0b8b':1943206}

def remote(target,command,**kwargs):return control.ssh(target,command,**kwargs)
def clean_kernel(before,after):
    # dmesg is a ring: a shifted beginning is normal, but the last observed
    # boundary must still exist exactly once or coverage cannot be established.
    previous=before.splitlines();following=after.splitlines()
    require(previous,'Missing kernel-log baseline.')
    boundary=previous[-32:]
    matches=[i for i in range(len(following)-len(boundary)+1) if following[i:i+len(boundary)]==boundary]
    require(len(matches)==1,'Kernel log coverage was lost during staging; inspect before retrying.')
    text='\n'.join(following[matches[0]+len(boundary):]).lower()
    require(not any(s in text for s in ('timeout','i/o error','ext4-fs error','mmc error')),
            'SD/controller errors appeared during staging. No update triggered; inspect the card.')

def executor_policy(target):
    """A local transaction may borrow the executor, never the cloud downloader."""
    settings=control.settings(target)
    disabled=settings.get('updater_disabled')=='yes'
    require(settings.get('updater_disabled') in ('yes','no'), 'Updater policy is unknown.')
    require(settings.get('updater_runtime')==('blocked' if disabled else 'enabled'),
            'Updater policy has not taken effect; reboot before a local update.')
    pid=remote(target,'pidof upgrade || true').strip()
    require((not pid) if disabled else pid.isdecimal(),
            'Native updater process does not match the persistent policy.')
    return disabled


def start_local_executor(target):
    # Called only after verified payload staging and watchdog handoff. On any
    # subsequent pre-trigger failure dispatch requests a normal reboot, which
    # stops this worker and restores the persistent disabled startup policy.
    require(executor_policy(target),'Local executor requires blocked cloud update entries.')
    remote(target,'''set -eu
 test -f /data/eufy-control/updater-disabled
 test ! -L /data/eufy-control/updater-disabled
 test -z "$(pidof upgrade || true)"
 (trap '' HUP; export PATH=/system/streaming-v1:/system/bin:/bin:/sbin:/usr/bin:/usr/sbin; exec /system/bin/upgrade) </dev/null >/tmp/eufy-local-update-executor.log 2>&1 &
 n=0
 while test -z "$(pidof upgrade || true)"; do
   n=$((n+1)); test "$n" -lt 11; sleep 1
 done
 pid=$(pidof upgrade)
 case "$pid" in ''|*[!0-9]*) exit 1;; esac
 test "$(readlink /proc/$pid/exe)" = /system/bin/upgrade
''')


# Stock streaming after a recorded start-up refusal, with nothing left to refuse the next boot.
FALLBACK_STATUSES=('persistent-tuning-fallback','previous-unconfirmed-boot','launcher-refused-stock-fallback','prepare-refused-stock-fallback')
FALLBACK_STARTUP='''test "$(cat /proc/sys/kernel/random/boot_id)" = BOOT
case "$(cat /tmp/eufy-streaming/status)" in '''+'|'.join(FALLBACK_STATUSES)+''') ;; *) exit 1;; esac
test -f /data/eufy-streaming/boot-failed
test ! -L /data/eufy-streaming/boot-failed
for marker in boot-pending tuning-boot-pending recording-boot-pending capture-boot-pending; do
 test ! -e "/data/eufy-streaming/$marker"
 test ! -L "/data/eufy-streaming/$marker"
done
'''

def preflight(target,state):
    control.identity(target)
    require(remote(target,'cat /userdata/user_info/ota_label',binary=True)==bytes(4),'Native update pending or unknown.')
    disabled=executor_policy(target)
    boot=remote(target,'cat /proc/sys/kernel/random/boot_id').strip()
    require(re.fullmatch('[0-9a-f-]{36}',boot),'Invalid boot identity.')
    device.partitions(remote(target,'cat /proc/mtd'))
    require(hashlib.sha256(remote(target,'cat /system/bin/upgrade',binary=True)).hexdigest()==UPGRADE_SHA,
            'Native updater differs from the reviewed binary.')
    fallback=load(state/'root-update.json').get('from_fallback_boot') if (state/'root-update.json').exists() else None
    require(fallback is None or re.fullmatch('[0-9a-f-]{36}',fallback),'Invalid recorded fallback boot.')
    remote(target,'set -eu\n'+(FALLBACK_STARTUP.replace('BOOT',fallback) if fallback else 'test "$(cat /tmp/eufy-streaming/status)" = confirmed\n')+'''
test ! -e /data/eufy-streaming/boot-pending
test ! -e /data/eufy-streaming/trial
test ! -L /data/eufy-control/updater-disabled
test ! -d /tmp/eufy-local-only
test ! -e /data/eufy-control/network-boot-trial
test ! -e /userdata/user_info/.eufy-rtsp-config-lock
test ! -e /userdata/user_info/.eufy-motion-lock
test ! -e /userdata/user_info/.eufy-osd-lock
for f in /tmp/appfs.img /tmp/uImage /tmp/appfs.img.md5 /tmp/uImage.md5 /tmp/root-uclibc-1.1.ksquashfs /tmp/u-boot-with-spl.bin /userdata/user_info/ota_label.local-update; do
 test ! -e "$f"
 test ! -L "$f"
done
awk '$2=="/media/mmcblk0p1" && $3=="ext4" && $4~/(^|,)rw(,|$)/ {ok=1} END {exit !ok}' /proc/mounts
''')
    target_session=firmware_target(state)
    for path in ('/userdata/user_info/info.ini','/userdatabak/user_info/info_bak.ini'):
        cfg=device.ini(remote(target,'cat '+path))
        require(cfg.get('indoorusrinfo','domain',fallback='').strip()==target_session['cloud_domain'],'Cloud domain differs from original region.')
    return boot

def read_rooted_target(target):
    """Read migration identity over the already enrolled, pinned SSH transport."""
    identity=control.identity(target)
    require(target['port']==2222,'Migration requires the reviewed recovery SSH port.')
    sn=device.ini(remote(target,'cat /param/dev_info/nv.ini')).get('dev_info','indoor_sn',fallback='').strip()
    require(hashlib.sha256(sn.encode()).hexdigest()==identity['identity_sha256'],'Camera identity changed during migration.')
    from common import DOMAINS
    domains=[device.ini(remote(target,'cat '+p)).get('indoorusrinfo','domain',fallback='').strip()
             for p in ('/userdata/user_info/info.ini','/userdatabak/user_info/info_bak.ini')]
    require(domains[0] in DOMAINS and domains[0]==domains[1],'Original cloud region is not consistent; restore it before migration.')
    device.partitions(remote(target,'cat /proc/mtd'))
    remote(target,'cd /system/streaming-v1 && md5sum -c manifest.md5')
    return {'schema':1,'transport':'pinned-ssh','station_sn':sn,'firmware':'2.3.2.4',
            'cloud_domain':domains[0],'ssh_key_sha256':sha(Path(target['key']))}

def create(target,camera,source=None):
    original=Path(source or Path(target['key']).parent)
    legacy=not source and not (original/'session.json').exists()
    if legacy:
        s=read_rooted_target(target)
    else:
        original=private_dir(original);s=session(original)
        require(hashlib.sha256(s['station_sn'].encode()).hexdigest()==target['identity_sha256'],'Original installation belongs to a different camera.')
        require(Path(target['key']).resolve()==(original/'ssh_key').resolve(),'Installation key does not match enrolled SSH identity.')
    state=new_state()
    if legacy:
        save(state/'rooted-target.json',s)
        save(state/'network.json',{'camera_ip':target['host']})
    else:
        for name in ('session.json','network.json'):
            save(state/name,load(original/name))
    for name,source in [('ssh_key',target['key']),('known_hosts',target['known_hosts'])]:
        shutil.copyfile(source,state/name);(state/name).chmod(0o600)
    import subprocess
    (state/'ssh_key.pub').write_bytes(subprocess.check_output(['ssh-keygen','-y','-f',str(state/'ssh_key')]))
    (state/'ssh_key.pub').chmod(0o600)
    n=load(state/'network.json');n['camera_ip']=target['host'];save(state/'network.json',n)
    save(state/'root-update.json',{'schema':1,'camera':camera,'identity_sha256':target['identity_sha256'],
        'stage_dir':'/media/mmcblk0p1/.eufy-update-'+secrets.token_hex(8),'phase':'created'})
    return state

# home_security md5 -> folder holding the update helper for that running base.
HELPER_BASES={'38fa5e1a9f288242b3f4921b11ae1643':DIAG/'base-2.3.2.4','d7e9fbdc10e624ea6e7fa1466dd2f5b6':DIAG}
# Source, executable, whether it is built for the stage directory.
HELPERS=(('card_probe.c','card-probe',False),('staged_readback.c','staged-readback',True),
         ('staged_write.c','staged-write',True),('update_watchdog.c','update-watchdog',False))

def helper_sources():
    """Every file the helpers compile for any running base, local includes too."""
    found=[]
    pending=[DIAG/s for s,_,_ in HELPERS]+[home/'update_watchdog.c' for home in HELPER_BASES.values()]
    while pending:
        path=pending.pop()
        if path in found:continue
        found.append(path)
        pending+=[path.parent/n for n in re.findall(r'#include "([^"]+)"',path.read_text())]
    return sorted(found)

def helpers(state,record,running=None):
    from build import cache_dir,ZIG
    zig=next(state.glob('build-*/'+ZIG+'/zig'),None)
    require(zig is not None,'Built compiler is missing; rebuild preparation.')
    folder=state/'update-tools';folder.mkdir(mode=0o700,exist_ok=True)
    import subprocess
    base=[str(zig),'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float','-static','-Os','-Wl,--build-id=none','-s']
    for source,name,staged in HELPERS:
        flags=['-DSTAGE_DIR="'+record['stage_dir']+'"'] if staged else []
        home=HELPER_BASES[running] if running and source=='update_watchdog.c' else DIAG
        subprocess.run([*base,*flags,'-I',str(home),str(home/source),'-o',str(folder/name)],check=True,capture_output=True)
    b=load(state/'build.json')
    if device.readback_mode(b)=='paced-v1':
        # Use the exact already-built executable, not a separately rebuilt tool.
        reader=Path(b['image']).parent/'verified/streaming-v1/flash-readback'
        require(reader.is_file() and not reader.is_symlink(),'Verified firmware reader is missing.')
        data=reader.read_bytes()
        require(hashlib.sha256(data).hexdigest()==b['flash_readback']['sha256'] and
                hashlib.md5(data).hexdigest()==b['flash_readback']['md5'],'Verified firmware reader changed.')
        (folder/'flash-readback').write_bytes(data);(folder/'flash-readback').chmod(0o700)
    return folder

def checked_build(target,state):
    from build_sources import current
    b=load(state/'build.json')
    require(current(b) and sha(Path(b['image']))==b['sha256'] and sha(Path(b['kernel']))==b['kernel_sha256'],'Build integrity/source mismatch.')
    require(b['target_id_sha256']==target['identity_sha256'],'Image belongs to another camera.')
    return b

def pause_recording(target,state,boot):
    # Record intent before the stop request. A transport failure can hide a
    # successful drain; neither resume nor cancellation may silently assume
    # that recording is still running. Rechecking an already stopped mapping
    # is idempotent; firmware/reboot dispatches remain strictly one-attempt.
    from recording_status import stop_for_restart
    marker=state/'recording-pause.json'
    previous=load(marker) if marker.exists() else {}
    receipt={'phase':'stop-requesting','boot':boot}
    save(marker,receipt)
    if previous.get('phase')!='drained' or previous.get('boot')!=boot:
        print('Finishing the current recording before preparing the update…',flush=True)
    result=stop_for_restart(target,remote)
    require(remote(target,'cat /proc/sys/kernel/random/boot_id').strip()==boot,
            'Camera restarted while recording was stopping; prepare the update again.')
    receipt.update(phase='drained',result=result)
    save(marker,receipt)
    save(state/'recording-stop.json',result)

def report_recording_pause(state,root,camera):
    if not (state/'recording-pause.json').exists() or (state/'root-update-attempt.json').exists():return
    import shlex
    reboot=shlex.join(['./eufyctl','--config-dir',str(root),'reboot',camera,'--apply'])
    print('SD recording may be paused. Resume this update, or restore recording with:\n'+reboot,flush=True)

def stage(target,state,record,payload=None):
    b=checked_build(target,state)
    boot=preflight(target,state)
    before=remote(target,'dmesg')
    (state/'kernel-before-stage.log').write_text(before);(state/'kernel-before-stage.log').chmod(0o600)
    require(re.fullmatch(r'/media/mmcblk0p1/\.eufy-update-[0-9a-f]{16}',record['stage_dir']),'Unsafe stage path.')
    running=remote(target,'md5sum /system/bin/home_security').split()[0]
    require(running in HELPER_BASES,'Camera executable is not a reviewed vendor base.')
    tools=helpers(state,record,running)
    # Helpers live only in a unique private RAM directory; no trigger paths yet.
    runtime='/tmp/eufy-update-'+record['stage_dir'].rsplit('-',1)[1]
    remote(target,'test ! -L '+runtime+'; umask 077; mkdir -p '+runtime)
    for p in tools.iterdir():
        remote(target,'umask 077; cat > '+runtime+'/'+p.name+'; chmod 700 '+runtime+'/'+p.name,input=p.read_bytes())
        require(remote(target,'md5sum '+runtime+'/'+p.name).split()[0]==hashlib.md5(p.read_bytes()).hexdigest(),'Helper upload mismatch.')
    reader_path=runtime+'/flash-readback' if device.readback_mode(b)=='paced-v1' else None
    pause_recording(target,state,boot)
    # Exact boot payload backups, never automatic rollback/replay.
    backup=state/'before-update';backup.mkdir(mode=0o700,exist_ok=True)
    for number,name,size in [(3,'appfs.img',0xe00000),(1,'kernel.img',0x280000)]:
        command,timeout,bound=device.firmware_read_command(b,'appfs' if number==3 else 'kernel',reader_path)
        require(bound==size,'Backup partition bound differs from firmware reader.')
        with progress('Backing up the current '+('firmware' if number==3 else 'kernel')):
            data=remote(target,command,binary=True,timeout=timeout)
        require(len(data)==size,'Short pre-update flash readback.')
        path=backup/name
        if path.exists():require(path.read_bytes()==data,'Camera boot image changed since preparation.')
        else:path.write_bytes(data);path.chmod(0o600)
        if number==1:require(data.startswith(Path(b['kernel']).read_bytes()) or any(hashlib.sha256(data[:n]).hexdigest()==h for h,n in VENDOR_KERNELS.items()),'Current kernel is not an identical vendor kernel.')
    require(json.loads(remote(target,runtime+'/card-probe',timeout=40))['verified_direct_read'],'SD direct-read probe failed.')
    sd=record['stage_dir'];require(re.fullmatch(r'/media/mmcblk0p1/\.eufy-update-[0-9a-f]{16}',sd),'Unsafe stage path.')
    remote(target,"set -e; free=$(/bin/busybox df -k /media/mmcblk0p1 | awk 'END {print $4}'); case \"$free\" in ''|*[!0-9]*) exit 1;; esac; test \"$free\" -ge 32768; test ! -L "+sd+'; umask 077; mkdir -p '+sd)
    payloads={}
    files=payload or {'appfs.img':Path(b['image']),'uImage':Path(b['kernel'])}
    for name,path in [('appfs.img',files['appfs.img']),('uImage',files['uImage'])]:
        data=path.read_bytes();digest=hashlib.md5(data).hexdigest()
        print('Staging and direct-reading '+name+'…',flush=True)
        written=json.loads(remote(target,runtime+'/staged-write '+name+' '+str(len(data)),input=data,timeout=150))
        require(written.get('bytes')==len(data) and written.get('paced') is True
                and written.get('flash_written') is False,'Paced staging did not complete; no update triggered.')
        save(state/('staged-write-'+name+'.json'),written)
        back=remote(target,runtime+'/staged-readback '+name,binary=True,timeout=90)
        require(back==data,'SD direct-read mismatch; no update triggered.')
        payloads[name]={'bytes':len(data),'md5':digest,'sha256':hashlib.sha256(data).hexdigest()}
    after=remote(target,'dmesg')
    (state/'kernel-after-stage.log').write_text(after);(state/'kernel-after-stage.log').chmod(0o600)
    clean_kernel(before,after)
    save(state/'kernel-review.json',{'passed':True,'before_sha256':hashlib.sha256(before.encode()).hexdigest(),'after_sha256':hashlib.sha256(after.encode()).hexdigest()})
    require(preflight(target,state)==boot,'Camera rebooted during staging.')
    pid=remote(target,'pidof home_security').strip();require(pid.isdecimal(),'Ambiguous camera application PID.')
    wd=runtime+'/update-watchdog '+pid
    require(json.loads(remote(target,wd+' inspect'))['stock_code'],'Watchdog handoff is not in its original state.')
    require(json.loads(remote(target,wd+' check'))['result']==0,'Watchdog preflight refused; no flash triggered.')
    record.update(phase='prepared',boot=boot,pid=pid,runtime=runtime,payloads=payloads,stock=bool(payload),
                  image_sha256=payloads['appfs.img']['sha256'] if payload else b['sha256'],
                  helper_md5={p.name:hashlib.md5(p.read_bytes()).hexdigest() for p in tools.iterdir()})
    save(state/'root-update.json',record)
    return record

def dispatch(target,state,record,before_trigger=None):
    require(not (state/'root-update-attempt.json').exists(),'An update was already attempted; verify only, never replay.')
    require(preflight(target,state)==record['boot'],'Camera rebooted; prepare again before update.')
    require(remote(target,'pidof home_security').strip()==record['pid'],'Camera application restarted; prepare again.')
    b=load(state/'build.json')
    from build import VENDOR
    require(record['image_sha256']==(VENDOR['appfs.img'][2] if record.get('stock') else b['sha256']),'Prepared image changed.')
    from build_sources import current
    require(current(b),'Firmware sources changed after preparation.')
    for name,digest in record['helper_md5'].items():
        require(name in ('card-probe','staged-readback','staged-write','update-watchdog','flash-readback') and re.fullmatch('[0-9a-f]{32}',digest),'Invalid helper receipt.')
        require(remote(target,'md5sum '+record['runtime']+'/'+name).split()[0]==digest,'Staged helper changed.')
    # Includes legacy prepared sessions that staged while recording was active.
    # Stop before the potentially slow direct reads, not only before OTA.
    pause_recording(target,state,record['boot'])
    before=remote(target,'dmesg')
    for name,expected in record['payloads'].items():
        print('Final SD readback: '+name+'…',flush=True)
        data=remote(target,record['runtime']+'/staged-readback '+name,binary=True,timeout=90)
        require(len(data)==expected['bytes'] and hashlib.sha256(data).hexdigest()==expected['sha256'],'Staged image changed; no flash triggered.')
    clean_kernel(before,remote(target,'dmesg'))
    # Publish the irreversible-attempt journal BEFORE handoff or trigger files.
    disabled=executor_policy(target)
    attempt={'phase':'preparing-trigger','boot_before':record['boot'],'image_sha256':record['image_sha256'],'stock':bool(record.get('stock')),'automatic_retry_allowed':False,'updater_disabled_before':disabled}
    save(state/'root-update-attempt.json',attempt)
    wd=record['runtime']+'/update-watchdog '+record['pid'];armed=False;trigger=False
    old_handler=signal.getsignal(signal.SIGINT)
    signal.signal(signal.SIGINT,lambda *_:print('Update in progress; leave power connected. Dispatch will not be repeated.',flush=True))
    try:
        for name,item in record['payloads'].items():
            remote(target,'set -e; umask 077; cat > /tmp/'+name+'.md5',input=item['md5'].encode())
            require(remote(target,'cat /tmp/'+name+'.md5').strip()==item['md5'],'Checksum sidecar readback failed.')
        remote(target,'set -e; ln -s '+record['stage_dir']+'/appfs.img /tmp/appfs.img; ln -s '+record['stage_dir']+'/uImage /tmp/uImage; sync')
        armed=True;attempt['phase']='watchdog-handoff-requested';save(state/'root-update-attempt.json',attempt)
        require(json.loads(remote(target,wd+' arm'))['result']==0,'Native watchdog handoff failed.')
        for _ in range(12):
            if json.loads(remote(target,wd+' inspect'))['native_disable_confirmed']:break
            time.sleep(1)
        else:raise Stop('Native watchdog disable was not confirmed.')
        if disabled:
            attempt['phase']='local-executor-starting';save(state/'root-update-attempt.json',attempt)
            start_local_executor(target)
        if before_trigger:before_trigger()
        require(remote(target,'cat /userdata/user_info/ota_label',binary=True)==bytes(4),'OTA label changed before dispatch.')
        remote(target,'set -e; umask 077; cat > /userdata/user_info/ota_label.local-update; sync',input=bytes([2,0,0,0]))
        attempt['phase']='trigger-dispatching';save(state/'root-update-attempt.json',attempt);trigger=True
        try:remote(target,'set -e; mv /userdata/user_info/ota_label.local-update /userdata/user_info/ota_label; sync',timeout=20)
        except (Stop,OSError):pass # Transport failure is ambiguous: verify, never replay.
        print('Native update dispatched. Waiting for reboot and firmware readback; keep power connected.',flush=True)
    except BaseException:
        if armed and not trigger:
            # Native watchdog may be disabled; recover through a normal reboot.
            attempt['phase']='pre-trigger-failed-reboot-requested';save(state/'root-update-attempt.json',attempt)
            try:remote(target,'sync; reboot',timeout=10)
            except Exception:pass
        raise
    finally:signal.signal(signal.SIGINT,old_handler)

CLOCK_LIMIT=5;CLOCK_WAIT=180
def clock_offset(target,boot):
    """The interval (low, high) that camera time minus this Mac's lies in, bounded by the round trip,
    or None when this Mac's own clock stepped during the reading. The reading must come from this boot."""
    before=time.time();start=time.monotonic()
    answer=remote(target,'cat /proc/sys/kernel/random/boot_id; date +%s').split()
    elapsed=time.monotonic()-start;after=time.time()
    require(len(answer)==2 and answer[1].isdecimal(),'The camera clock could not be read.')
    require(answer[0]==boot,'Camera boot changed while its clock was being checked. Inspect startup, then resume with --inspected-boot '+answer[0][:8]+'; no update or reboot was repeated.')
    if abs(after-before-elapsed)>=1:return None
    # The camera reports whole seconds, read somewhere inside the round trip.
    return int(answer[1])-after,int(answer[1])+1-before

def record_clock_correction(root,camera,result):
    """Keep a manual clock correction with the update that is waiting on that boot's clock."""
    index=Path(root)/'updates'/(control.alias(camera)+'.json')
    if not index.exists():return False
    state=Path(load(index).get('state',''));path=state/'root-update-attempt.json'
    if not path.exists():return False
    with lock(state):
        attempt=load(path)
        if attempt.get('phase')!='trigger-dispatching' or attempt.get('observed_boot')!=result['boot']:return False
        # Two entries per correction: the request, written before the clock is touched, then its verified result.
        attempt.setdefault('clock_corrections',[]).append({k:result[k] for k in ('boot','outcome','before_offset_seconds','after_offset_seconds','timezone','time') if k in result})
        save(path,attempt)
    return True

STARTUP_ADVICE=('Inspect the start-up before retrying; no update is repeated. If RTSP was switched off, save it again with '
                'rtsp CAMERA enable --apply, restart the camera normally (reboot CAMERA --apply), then resume with update CAMERA --inspected-boot BOOT, '
                'which reads and records the new boot\'s clock before any other check (clock CAMERA shows it; clock CAMERA set --apply corrects it once). If this image cannot start, see update --supersede-failed in the installer reference.')

def verify(target,state,inspected=None):
    attempt=load(state/'root-update-attempt.json')
    require(not attempt.get('stock'),'This is a stock restore, not an update. Finish checking it with uninstall; nothing is sent again.')
    require(attempt['phase']=='trigger-dispatching','No verified dispatch checkpoint. Inspect the saved attempt; no automatic replay.')
    require(inspected is None or 'observed_boot' in attempt,'--inspected-boot applies only after the update reboot was confirmed.')
    def checkpoint(stage):
        attempt['verification_stage']=stage
        save(state/'root-update-attempt.json',attempt)
    if 'observed_boot' in attempt:
        checkpoint('checking-observed-boot')
        boot=attempt['observed_boot']
        require(isinstance(boot,str) and re.fullmatch(r'[0-9a-f-]{36}',boot),
                'Invalid saved reboot identity; inspect the update record.')
        current=device.identity(state)
        if inspected is not None:
            require(current!=boot,'The camera is still on the boot the update confirmed; resume without --inspected-boot.')
            require(re.fullmatch(r'[0-9a-f]{8}[0-9a-f-]{0,28}',inspected) and current.startswith(inspected),
                    'The camera is not on the inspected boot. Nothing was changed.')
            # Kept in the record; the boot must still pass every check below.
            attempt.setdefault('inspected_boots',[]).append({'observed':boot,'accepted':current,'time':time.time()})
            attempt['observed_boot']=current;save(state/'root-update-attempt.json',attempt)
            print('Checking inspected boot '+current[:8]+' in place of '+boot[:8]+'.',flush=True)
            boot=current
        require(current==boot,
                'Camera boot changed after the update reboot was confirmed. Inspect startup, then resume with --inspected-boot '+current[:8]+'; no update or reboot was repeated.')
    else:
        checkpoint('waiting-reboot')
        boot=device.wait_reboot(state,attempt['boot_before'],seconds=240)
        attempt['observed_boot']=boot
        # Persist before health/readbacks so a lost network cannot accept a
        # subsequent fallback boot as the originally observed successful boot.
        save(state/'root-update-attempt.json',attempt)
    checkpoint('checking-clock')
    # The camera sets its clock some tens of seconds into a boot; allow for that before judging it.
    deadline=time.monotonic()+CLOCK_WAIT
    reading=None
    while True:
        sample=clock_offset(target,boot)
        if sample is not None:reading=sample
        # The whole interval must be inside the limit: a slow round trip proves nothing and is read again.
        if (sample is not None and -CLOCK_LIMIT<=sample[0]<=sample[1]<=CLOCK_LIMIT) or time.monotonic()>=deadline:break
        time.sleep(5)
    require(reading is not None,'This Mac\'s clock kept changing while the camera clock was read. Resume with update CAMERA; no update is repeated.')
    low,high=reading;passed=-CLOCK_LIMIT<=low<=high<=CLOCK_LIMIT
    # Every reading stays with the update: a failed one is not replaced by the pass after a correction.
    attempt.setdefault('clock_checks',[]).append({'boot':boot,'offset_seconds':[round(low,3),round(high,3)],'passed':passed,'time':time.time()})
    save(state/'root-update-attempt.json',attempt)
    require(passed,'The camera clock is between '+str(round(low,1))+' and '+str(round(high,1))+' s from this Mac on the new boot. '
            'clock CAMERA shows the offset and whether the camera is syncing. If it does not sync by itself, set it once with '
            'clock CAMERA set --apply (the timezone is kept; the correction is recorded with this update), then resume with update CAMERA; '
            'no update is repeated.')
    checkpoint('checking-startup')
    print('Camera rebooted (clock within '+str(max(1,round(max(abs(low),abs(high)))))+' s of this Mac). Checking streaming startup…',flush=True)
    # Full partition readback competes with the boot-time frame-rate sample.
    # Let normal startup finish first; still require readback plus final health
    # before recording success. This is not a substitute for image verification.
    device.health(state,'confirmed',expected_boot=boot,advice=STARTUP_ADVICE)
    checkpoint('reading-firmware')
    result=device.verify(state,backups=False)
    require(result['boot_id']==boot,'Camera boot changed during firmware readback; inspect the saved update.')
    checkpoint('checking-final-health')
    device.health(state,'confirmed',expected_boot=boot,advice=STARTUP_ADVICE)
    if attempt.get('updater_disabled_before'):
        checkpoint('checking-updater-block')
        require(executor_policy(target),'Persistent updater block was lost after the update.')
    attempt['phase']='verified';attempt['verification_stage']='complete';attempt['boot_after']=result['boot_id'];save(state/'root-update-attempt.json',attempt)
    print('Update verified. Existing SSH identity and streaming settings retained. No SYNC or cloud login used.',flush=True)

SUPERSEDE_LATCH='''set -eu
status=$(cat /tmp/eufy-boot-retry/status)
case "$status" in latched-refused|latched-crash) ;; *) exit 1;; esac
# The saved profile's marker for that boot: it ties the refusal to now, and profile retry can clear it.
path=/data/eufy-streaming/tuning-boot-pending
test -f "$path"
test ! -L "$path"
test "$(cat "$path")" = BOOT
if test "$status" = latched-crash; then
 # The camera re-arms a crash latch by itself, twice, while it has a saved profile.
 # Only a latch it cannot or can no longer re-arm is final.
 test "$(sed -n 2p /data/eufy-streaming/boot-failed)" = startup-crash-recovery
 if test -f /data/eufy-streaming/tuning-profile && test ! -L /data/eufy-streaming/tuning-profile; then
  test "$(cat /data/eufy-streaming/boot-rearmed 2>/dev/null)" = 2
 fi
fi
echo latched
'''

def supersede(target,state,inspected):
    """Close an attempt whose installed image can never pass start-up. The record is kept."""
    path=state/'root-update-attempt.json'
    require(path.exists(),'No update attempt is recorded; nothing to supersede.')
    attempt=load(path)
    require(attempt.get('phase')=='trigger-dispatching' and 'observed_boot' in attempt and not attempt.get('stock'),
            'Only a dispatched update whose reboot was confirmed can be superseded.')
    current=device.identity(state)
    require(re.fullmatch(r'[0-9a-f]{8}[0-9a-f-]{0,28}',inspected) and current.startswith(inspected),
            'The camera is not on the inspected boot. Nothing was changed.')
    def read(command):
        try:return remote(target,command)
        except Stop:return ''
    status=read('cat /tmp/eufy-streaming/status').strip()
    require(status in FALLBACK_STATUSES,'The camera is not in a recorded start-up fallback; resume the update to verify it.')
    refused=read('test -f /data/eufy-streaming/boot-failed && test ! -L /data/eufy-streaming/boot-failed && cat /data/eufy-streaming/boot-failed').split()
    require(refused and re.fullmatch('[0-9a-f-]{36}',refused[0]) and refused[0] not in (current,attempt.get('boot_before')),
            'No refused start-up is recorded on the camera.')
    # boot-failed outlives its refusal. The latch and a pending marker that names the same boot tie it to now.
    require(read(SUPERSEDE_LATCH.replace('BOOT',refused[0])).strip()=='latched',
            'The recorded refusal is not what holds this camera in fallback; start-up may recover without a new image.')
    # The dispatched image is what is installed: a start-up failure, not a partial write.
    result=device.verify(state,backups=False)
    require(result['boot_id']==current and result['image_sha256']==attempt['image_sha256'],'Installed firmware is not the dispatched image.')
    shutil.copyfile(path,state/'root-update-attempt.before-supersede.json');(state/'root-update-attempt.before-supersede.json').chmod(0o600)
    # The fallback boot's own clock reading goes with the evidence; an earlier boot's says nothing about it.
    sample=clock_offset(target,current)
    attempt.update(phase='superseded',superseded={'time':time.time(),'boot':current,'status':status,'refused_boot':refused[0],
                                                    'clock_offset_seconds':[round(sample[0],3),round(sample[1],3)] if sample else None})
    save(path,attempt)
    print('Recorded: the installed image did not start and the camera fell back. The attempt is kept as superseded.\n'
          'Clear the refused start-up (profile '+load(state/'root-update.json').get('camera','CAMERA')+' retry --apply), then update with --from-fallback '+current[:8]+'.',flush=True)

def refresh_onvif(target,camera):
    # A firmware update leaves the optional package in /data as it was.
    try:
        from onvif_persistent import refresh
        if refresh(target,remote,control.rtsp).get('package_current') is not False:return
        print('Replacing the optional ONVIF package with the current one…',flush=True)
        refresh(target,remote,control.rtsp,apply=True)
        print('ONVIF package replaced.',flush=True)
    except Exception as e:
        print('The optional ONVIF package was not refreshed: '+(str(e) if isinstance(e,Stop) else type(e).__name__)+
              '\nCheck it with: ./eufyctl onvif '+camera,flush=True)

def select_state(root,target,args):
    """Resolve one durable resume pointer per camera; never bypass an attempt."""
    indexes=control.directory(root/'updates')
    index=indexes/(control.alias(args.camera)+'.json')
    previous=None
    if index.exists():
        saved=load(index)
        require(saved.get('schema')==1 and saved.get('identity_sha256')==target['identity_sha256'],
                'Saved update belongs to a different camera. Inspect the update record before continuing.')
        try:previous=private_dir(Path(saved['state']))
        except FileNotFoundError:raise Stop('Saved update directory is missing. Restore it before starting another update.') from None
        old=load(previous/'root-update.json')
        require(old.get('identity_sha256')==target['identity_sha256'],'Saved update identity changed.')
    explicit=getattr(args,'state',None)
    if explicit:
        state=private_dir(explicit)
        if previous and previous!=state and (previous/'root-update-attempt.json').exists():
            require(load(previous/'root-update-attempt.json').get('phase') in RESOLVED,
                    'Another update attempt is unresolved. Run update '+args.camera+' without --state to verify it first.')
    elif previous:
        state=previous
        attempt=load(state/'root-update-attempt.json') if (state/'root-update-attempt.json').exists() else None
        if attempt and attempt.get('phase')=='stock-network-confirmed':
            # The camera was restored to stock and installed again since.
            state=create(target,args.camera,getattr(args,'installation_state',None))
        elif attempt and attempt.get('phase')=='superseded' and getattr(args,'supersede_failed',None) is None and getattr(args,'inspected_boot',None) is None:
            state=create(target,args.camera,getattr(args,'installation_state',None))
        elif attempt and attempt.get('phase')=='verified':
            from build_sources import current
            # An update from a fallback boot is new work even when the sources have not changed.
            if getattr(args,'from_fallback',None) is not None or not current(load(state/'build.json')):
                state=create(target,args.camera,getattr(args,'installation_state',None))
    else:
        state=create(target,args.camera,getattr(args,'installation_state',None))
    record=load(state/'root-update.json')
    require(record.get('identity_sha256')==target['identity_sha256'],'Update session belongs to another camera.')
    require(sha(Path(target['key']))==sha(state/'ssh_key'),'Update session SSH key differs from the enrolled camera key.')
    save(index,{'schema':1,'identity_sha256':target['identity_sha256'],'state':str(state)})
    return state

def run(args):
    root=control.directory(args.config_dir)
    with lock(root):
        target=control.target_load(root,args.camera)
        state=select_state(root,target,args)
        print('Private update session: '+str(state),flush=True)
        import shlex
        resume=['./eufyctl','--config-dir',str(root),'update',args.camera]
        if root==Path.home()/'.config/eufyctl':resume=['./eufyctl','update',args.camera]
        print('Resume: '+shlex.join(resume),flush=True)
        with lock(state):
            record=load(state/'root-update.json')
            require(record['identity_sha256']==target['identity_sha256'],'Update session belongs to another camera.')
            require(sha(Path(target['key']))==sha(state/'ssh_key'),'Update session SSH key differs from the enrolled camera key.')
            inspected=getattr(args,'inspected_boot',None)
            failed=getattr(args,'supersede_failed',None);fallback=getattr(args,'from_fallback',None)
            require(sum(x is not None for x in (inspected,failed,fallback))<=1,'Use one of --inspected-boot, --supersede-failed and --from-fallback.')
            if (state/'root-update-attempt.json').exists() and load(state/'root-update-attempt.json').get('phase')=='superseded':
                raise Stop('This update was superseded; its record is kept. Start the next one with update '+args.camera+' and no --state.')
            if failed is not None:
                require(not args.prepare_only,'--supersede-failed inspects the camera; it does not combine with --prepare-only.')
                supersede(target,state,failed);return
            pending=(state/'root-update-attempt.json').exists() and load(state/'root-update-attempt.json')['phase']!='verified'
            require(fallback is None or not (pending or args.prepare_only),
                    '--from-fallback starts a new update; resolve or supersede the recorded attempt first.')
            require(inspected is None or (pending and not args.prepare_only),
                    '--inspected-boot only resumes the verification of a dispatched update; nothing was built or sent.')
            if (state/'root-update-attempt.json').exists():
                if load(state/'root-update-attempt.json')['phase']=='verified':
                    print('This update is already verified; no flash repeated.')
                else:verify(target,state,inspected)
                if not args.prepare_only:
                    update_cleanup.after_update(target,root,args.camera)
                    refresh_onvif(target,args.camera)
                return
            previous_pause=(state/'recording-pause.json').exists()
            if previous_pause:report_recording_pause(state,root,args.camera)
            from build import build,prepare
            from build_sources import current,experimental,valid_features,private_features
            saved=load(state/'build.json') if (state/'build.json').exists() else None
            requested=record.get('requested_build_features',[])
            require(valid_features(requested),'Unrecognized requested candidate features; no build or update dispatched.')
            built=private_features(saved.get('sources',{}).get('features',[])) if saved else []
            if private_features(requested):
                require(saved is not None and built==private_features(requested) and current(saved),
                        'The requested private candidate is not ready. Finish its private build; a normal image will not be substituted.')
            if saved is None or not current(saved):
                require(not built,
                        'The private candidate sources changed. Rebuild that candidate explicitly; a normal image will not be substituted.')
                prepare(state);build(state)
            b=checked_build(target,state)
            s=firmware_target(state);print('Built for '+s['station_sn'][:6]+' …'+s['station_sn'][-4:]+'.\nImage SHA-256: '+b['sha256'],flush=True)
            if args.prepare_only:
                print('Build ready. No files staged and no recording paused by this preparation.',flush=True)
                return
            try:
                from prompts import confirm_camera
                print('Keep power and the SD card connected until the update finishes.',flush=True)
                require(confirm_camera('Update',s,args.camera),'Update cancelled before dispatch.')
                if fallback is not None:
                    boot=device.identity(state)
                    require(re.fullmatch(r'[0-9a-f]{8}[0-9a-f-]{0,28}',fallback) and boot.startswith(fallback),
                            'The camera is not on the inspected fallback boot. Nothing was changed.')
                    record['from_fallback_boot']=boot;save(state/'root-update.json',record)
                elif record.pop('from_fallback_boot',None):save(state/'root-update.json',record)
                if record.get('phase')=='prepared' and record.get('image_sha256')==b['sha256'] and preflight(target,state)==record.get('boot'):
                    print('Reusing staged payloads; final direct-read checks will run before dispatch.',flush=True)
                else:record=stage(target,state,record)
                dispatch(target,state,record);verify(target,state)
                update_cleanup.after_update(target,root,args.camera)
                refresh_onvif(target,args.camera)
            except BaseException:
                if not previous_pause:report_recording_pause(state,root,args.camera)
                raise

# Our own folders on /data. eufy-control stays: the update hand-off reads its updater policy.
STOCK_REMOVES=('/data/eufy-streaming','/data/eufy-onvif','/data/eufy-ptz','/data/eufy-ptz-state','/data/eufy-audio-trial','/data/record.ini.before-continue-test')

def stock_payload():
    """Eufy's own appfs and kernel for the current base, as the build downloaded and pinned them."""
    from build import VENDOR,cache_dir,vendor_cache
    folder=vendor_cache(cache_dir());paths={}
    for name in ('appfs.img','uImage'):
        _,size,digest=VENDOR[name];path=folder/name
        require(path.is_file() and not path.is_symlink() and path.stat().st_size==size and sha(path)==digest,
                'Stock '+name+' is missing or changed; run update CAMERA --prepare-only first.')
        paths[name]=path
    return paths

def tcp_state(host,port):
    import socket
    try:
        with socket.create_connection((host,port),timeout=3):return 'open'
    except ConnectionRefusedError:return 'refused'
    except OSError:return 'silent'

def lan_mac(host):
    """The hardware address this Mac currently has for an IPv4 neighbour, or None."""
    return neighbour_hardware_address(host)

def pings(host):
    import subprocess
    return subprocess.run(['ping','-c','1','-t','3',host],capture_output=True).returncode==0

def verify_stock(target,state,seconds=900,settle=60,probe=None,alive=None,clock=time.time,sleep=time.sleep):
    """Stock firmware has no SSH. Wait for our SSH to go away in the reboot, then for the camera to
    answer pings with our SSH port closed for a full minute."""
    # The address alone is not the camera: DHCP can hand it to something else. Its hardware address is.
    mac=load(state/'stock-restore.json').get('mac') if (state/'stock-restore.json').exists() else None
    require(alive is not None or (isinstance(mac,str) and re.fullmatch('[0-9a-f]{2}(:[0-9a-f]{2}){5}',mac)),
            'The camera\'s hardware address was not recorded or is unreadable, so the restore stays unconfirmed. Confirm the camera in the Eufy app.')
    probe=probe or (lambda:tcp_state(target['host'],target['port']))
    alive=alive or (lambda:pings(target['host']) and lan_mac(target['host'])==mac)
    attempt=load(state/'root-update-attempt.json')
    require(attempt.get('stock') is True and attempt['phase']=='trigger-dispatching','No stock dispatch to check.')
    went_away=False;closed_since=None;end=clock()+seconds
    while clock()<end:
        port=probe()
        if port=='open':
            require(not went_away,'SSH answered again after the reboot: the custom firmware is still running. Check it with eufyctl status CAMERA.')
            closed_since=None
        else:
            went_away=True
            # Only a refusal shows that nothing listens there; no answer at all proves nothing.
            if port=='refused' and alive():
                closed_since=closed_since or clock()
                if clock()-closed_since>=settle:
                    attempt.update(phase='stock-network-confirmed',checked=clock());save(state/'root-update-attempt.json',attempt)
                    return
            else:closed_since=None
        sleep(5)
    raise Stop('The camera has not come back on the network refusing our SSH port. Leave power connected and check the Eufy app; the restore stays unconfirmed.')

# Attempts that need no further verification before other work starts.
RESOLVED=('verified','superseded','stock-network-confirmed')

def uninstall(args):
    root=control.directory(args.config_dir)
    with lock(root):
        # Stock firmware has no SSH, so a dispatched restore is found from local records alone.
        enrolled=root/(control.alias(args.camera)+'.json')
        require(enrolled.exists(),'Camera is not enrolled. Run eufyctl enroll with its existing SSH key and trusted known_hosts file.')
        target=load(enrolled);require(target.get('schema')==1,'Unsupported saved camera schema.')
        indexes=control.directory(root/'updates');index=indexes/(control.alias(args.camera)+'.json')
        pending=False
        if index.exists():
            entry=load(index);folder=Path(entry.get('state',''))
            if (folder/'root-update-attempt.json').exists():
                earlier=load(folder/'root-update-attempt.json')
                pending=earlier.get('stock') is True and earlier.get('phase')=='trigger-dispatching'
        # Only a new restore needs the camera's SSH identity.
        if not pending:target=control.target_load(root,args.camera)
        if index.exists():
            entry=load(index);saved=private_dir(Path(entry['state']))
            if (saved/'root-update-attempt.json').exists():
                earlier=load(saved/'root-update-attempt.json')
                if earlier.get('stock') and earlier.get('phase')=='trigger-dispatching':
                    # One camera's network state must never resolve another camera's dispatch.
                    require(entry.get('identity_sha256')==target['identity_sha256'] and
                            load(saved/'root-update.json').get('identity_sha256')==target['identity_sha256'],
                            'The recorded stock restore belongs to a different camera. Inspect '+str(saved)+'; nothing was checked or changed.')
                    require(not args.prepare_only,'A stock restore is dispatched and unconfirmed. Finish checking it with uninstall '+args.camera+
                            ' before preparing another; the camera was not contacted.')
                    # Dispatched and never confirmed: finish checking it. Nothing is staged or sent again.
                    print('A stock restore was already dispatched. Checking the camera; nothing is sent again.',flush=True)
                    require((saved/'stock-restore.json').exists() and isinstance(load(saved/'stock-restore.json').get('mac'),str),
                            'This restore did not record the camera\'s hardware address, so the device at its address cannot be identified. '
                            'Confirm it in the Eufy app and reconcile '+str(saved)+' by hand; nothing was checked or changed.')
                    with lock(saved):verify_stock(target,saved)
                    print('The camera is on the network without our SSH: it runs Eufy\'s stock firmware.',flush=True);return
                require(not (earlier.get('stock') and earlier.get('phase') not in RESOLVED),
                        'A stock restore stopped before its dispatch was recorded. Inspect '+str(saved)+' and the camera in the Eufy app; nothing is sent again.')
                require(earlier.get('phase') in RESOLVED,
                        'An update attempt is unresolved. Run update '+args.camera+' to verify it first.')
        state=create(target,args.camera,getattr(args,'installation_state',None))
        print('Private uninstall session: '+str(state),flush=True)
        with lock(state):
            from build import build,prepare
            prepare(state);build(state)
            checked_build(target,state)
            stock=stock_payload()
            s=firmware_target(state)
            if args.prepare_only:
                print('Stock files verified. Nothing staged and no recording paused.',flush=True);return
            from prompts import confirm_camera
            print('This removes the custom firmware and its SSH access. Keep power and the SD card connected.',flush=True)
            require(confirm_camera('Restore stock firmware on',s,args.camera),'Cancelled before anything was staged.')
            record=load(state/'root-update.json');fallback=getattr(args,'from_fallback',None)
            if fallback is not None:
                boot=device.identity(state)
                require(re.fullmatch(r'[0-9a-f]{8}[0-9a-f-]{0,28}',fallback) and boot.startswith(fallback),
                        'The camera is not on the inspected fallback boot. Nothing was changed.')
                record['from_fallback_boot']=boot;save(state/'root-update.json',record)
            mac=remote(target,'cat /sys/class/net/wlan0/address').strip().lower()
            require(re.fullmatch('[0-9a-f]{2}(:[0-9a-f]{2}){5}',mac),'The camera\'s hardware address could not be read; nothing was staged.')
            # Stock has no SSH: afterwards only this Mac's own view of that address can identify the camera.
            seen=lan_mac(target['host'])
            for _ in range(2):
                if seen:break
                pings(target['host']);time.sleep(1);seen=lan_mac(target['host'])
            require(seen,'This Mac has no hardware address for the camera\'s address ('+target['host']+'), so a restore could not be confirmed afterwards. '
                    'Run uninstall from the camera\'s own network segment; nothing was staged.')
            require(seen==mac,'The device this Mac sees at '+target['host']+' does not have the hardware address the camera reports (on a routed network it sees only the gateway), '
                    'so a restore could not be confirmed afterwards. Run uninstall from the camera\'s own network segment; nothing was staged.')
            save(state/'stock-restore.json',{'mac':mac})
            record=stage(target,state,record,payload=stock)
            # From here the restore is this camera's outstanding attempt: a second one must find it.
            save(index,{'schema':1,'identity_sha256':target['identity_sha256'],'state':str(state)})
            dispatch(target,state,record,before_trigger=lambda:remote(target,'rm -rf '+' '.join(STOCK_REMOVES)+'; sync'))
            print('Waiting for the camera to restart on stock firmware…',flush=True)
            verify_stock(target,state)
            print('The camera is back on the network without our SSH: it runs Eufy\'s stock firmware.'
                  '\nCheck it in the Eufy app. To install again: ./eufyctl install',flush=True)
