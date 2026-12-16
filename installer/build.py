"""Pinned stock download, personalized key-only SSH and opt-in streaming image."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import sys
import tarfile
import tempfile
import host
from common import HERE, DIAG, ROOT, Stop, require, private_dir, save, load, sha, run, download, firmware_target as session, progress

def compression_order(tree):
    """Group only added components for fragment compression; preserve content.

    Priorities change file placement, not XZ options, block size or permissions.
    Vendor files keep default priority; symlink targets are listed only once.
    """
    lines=[]
    for directory in ('streaming-v1','diagnostic'):
        for path in sorted((tree/directory).iterdir()):
            if path.is_symlink() or not path.is_file():continue
            with path.open('rb') as f:magic=f.read(4)
            priority=100 if path.suffix=='.so' or magic==b'\x7fELF' else 80 if path.suffix=='.sh' else 0
            if not priority:continue
            name=str(path.relative_to(tree))
            require(not any(c.isspace() for c in name),'Whitespace in firmware component name.')
            lines.append(f'{name} {priority}\n')
    return ''.join(lines)

VENDOR = {
 'appfs.img': ('WMjuQpRfLahPTmNe.T8410_release_V2.3.2.6-appfs.img',13402112,'9ce90d85d8498210ad888633e688da51c1f00549ab7e3e81c8e252c98a5f7d4a'),
 'uImage': ('MG9Xrfb6fLO6UFB4.T8410_release_V2.3.2.6-uImage',1943206,'81fb23e0a1d4565d4a00839741f00a1c5220e09548b901a28850f5441e8a0b8b'),
 'rootfs.img': ('96BXX1S5yeoQF22C.T8410_release_V2.3.2.6-root-uclibc-1.1.ksquashfs',4075520,'58603859f6db7109d3f4a8e89f046ba5549428cd8bc4b5b197881ad3f9971a23'),}
SOURCES = {
 'dropbear-2026.94.tar.bz2': ('https://dropbear.nl/mirror/releases/dropbear-2026.94.tar.bz2',2386978,'e098034a843699200c8c977a991fff73159735bf795d5f72ef672c41a6b1ae81')}
from clock_build import ARCHIVE as CLOCK_ARCHIVE, URL as CLOCK_URL, SIZE as CLOCK_SIZE, SHA256 as CLOCK_SHA
SOURCES[CLOCK_ARCHIVE]=(CLOCK_URL,CLOCK_SIZE,CLOCK_SHA)
ZIG_ARCHIVE,*_zig=host.zig_source()
SOURCES[ZIG_ARCHIVE]=tuple(_zig)
PCM_SHA='767b9a28f781f6d9b576c831c727cf2f9186bf356ecda7feda1d313544f0e629'

def cache_dir():
    p=Path.home()/'.cache/eufy-installer-v1'
    p.mkdir(parents=True,exist_ok=True,mode=0o700)
    return private_dir(p)

def vendor_cache(cache):
    """Vendor images live per version, so switching base never meets another version's files."""
    p=cache/('vendor-'+VENDOR['appfs.img'][2][:16]);p.mkdir(exist_ok=True,mode=0o700)
    return p

def prepare(state):
    require(host.supported(),'The firmware cannot be built on this computer. '+host.requirement())
    cache=cache_dir()
    for name,(remote,size,digest) in VENDOR.items():
        if os.environ.get('EUFY_GUIDE')!='1':print(f'Verifying vendor {name}…',flush=True)
        download('https://cdn-eu-public.eufylife.com/security/'+remote,vendor_cache(cache)/name,digest,size)
    for name,(url,size,digest) in SOURCES.items():
        if os.environ.get('EUFY_GUIDE')!='1':print(f'Verifying {name}…',flush=True)
        download(url,cache/name,digest,size)
    from fdk_headers import prepare as prepare_headers
    prepare_headers()
    save(state/'dependencies.json',{'schema':1,'vendor':{name:sha(vendor_cache(cache)/name) for name in VENDOR},'verified':True})
    from guide import say
    say('Downloads verified; no camera contacted.','✓ Eufy firmware and build tools downloaded and checked.')

def extract_archive(archive,dest):
    if Path(archive).suffix=='.zip':
        # Only the pinned, checksummed compiler comes as a zip.
        import zipfile
        with zipfile.ZipFile(archive) as f:
            root=Path(dest).resolve()
            for name in f.namelist():require((root/name).resolve().is_relative_to(root) and '\\' not in name,'Unsafe path in archive.')
            f.extractall(dest)
        # zipfile restores no execute bits, and Windows refuses to start a file without them.
        for path in Path(dest).rglob('*.exe'):path.chmod(0o700)
        return
    with tarfile.open(archive) as f: f.extractall(dest,filter='data')

def inventory(tree):
    result={}
    for p in [tree,*sorted(tree.rglob('*'))]:
        s=p.lstat();item={'mode':stat.S_IMODE(s.st_mode),'mtime':int(s.st_mtime)}
        if p.is_symlink():item.update(kind='link',target=os.readlink(p))
        elif p.is_file():item.update(kind='file',size=s.st_size,sha256=sha(p))
        elif p.is_dir():item.update(kind='directory')
        else:raise Stop('Unexpected firmware object.')
        result[str(p.relative_to(tree))]=item
    return result

def restore_script(original,temporary):
    # Inputs already validated; never insert arbitrary shell text.
    from common import DOMAINS, ipv4
    from urllib.parse import urlsplit
    require(original in DOMAINS,'Unreviewed original cloud domain.')
    u=urlsplit(temporary);ipv4(u.hostname)
    require(u.scheme=='http' and u.port is not None and 1024<=u.port<=65535 and temporary==f'http://{u.hostname}:{u.port}', 'Invalid temporary server URL.')
    # Write a one-time restore only for this exact redirect. Unrecognized values
    # are left intact; identity and pairing fields are preserved verbatim.
    return '''#!/bin/sh
set -eu
PATH=/system/bin:/bin:/sbin:/usr/bin:/usr/sbin
export PATH
restore_one() {
 file=$1
 test -f "$file" && test ! -L "$file"
 temp=$(mktemp "${file}.installer.XXXXXX")
 cp -p "$file" "$temp"
 if ! awk '
 /^[ \\t]*\\[/ { section=$0; sub(/^[ \\t]*\\[/,"",section); sub(/\\][ \\t\\r]*$/,"",section) }
 section=="indoorusrinfo" && /^[ \\t]*domain[ \\t]*=/ {
   count++; value=$0; sub(/^[^=]*=[ \\t]*/,"",value); sub(/[ \\t\\r]*$/,"",value)
   if(value!="@TEMP@" && value!="@ORIGINAL@") bad=1
   if(value=="@TEMP@") { print "domain=@ORIGINAL@"; next }
 }
 { print }
 END { if(count!=1 || bad) exit 1 }
 ' "$file" > "$temp"; then rm -f "$temp"; return 1; fi
 if cmp -s "$file" "$temp"; then rm -f "$temp"; return 0; fi
 test -e "${file}.before-installer" || cp -p "$file" "${file}.before-installer"
 sync; mv -f "$temp" "$file"; sync
}
restore_one /userdata/user_info/info.ini
restore_one /userdatabak/user_info/info_bak.ini
'''.replace('@TEMP@',temporary).replace('@ORIGINAL@',original)

def bootstrap_script(key_id, preserve=False):
    import re
    require(re.fullmatch(r'[0-9a-f]{24}',key_id),'Invalid bootstrap key identifier.')
    migration = """    test -f "$state/enabled"
    test ! -e "$state/disabled"
    test ! -e "$state/trial"
    test ! -e "$state/boot-pending"
    test ! -L "$state/quality"
    if test ! -e "$state/quality"; then
        printf 'detail\n' > "$state/quality"
    fi
""" if preserve else '    touch "$state/disabled"\n'
    return '''#!/bin/sh
set -eu
state=/data/eufy-streaming
awk '$2 == "/data" && $3 == "jffs2" && $4 ~ /(^|,)rw(,|$)/ {ok=1} END {exit !ok}' /proc/mounts
test ! -L "$state"
mkdir -p "$state"
chmod 700 "$state"
test ! -L "$state/disabled"
if test ! -f "$state/installer-@ID@"; then
@MIGRATION@    sync
    touch "$state/installer-@ID@"
    sync
fi
'''.replace('@ID@',key_id).replace('@MIGRATION@',migration)

def build(state):
    from build_sources import snapshot
    sources=snapshot()
    target=session(state);network=load(state/'network.json')
    cache=cache_dir();vendor=vendor_cache(cache)
    for name,(_,size,digest) in VENDOR.items():
        require((vendor/name).stat().st_size==size and sha(vendor/name)==digest,'Vendor image changed; run prepare.')
    for name,(_,size,digest) in SOURCES.items():
        require((cache/name).stat().st_size==size and sha(cache/name)==digest,'Compiler/source checksum mismatch.')
    for name,digest in json.loads((DIAG/'fdk-header-manifest.json').read_text())['files'].items():
        require(sha(cache/'fdk-headers'/name)==digest,'Codec header checksum mismatch.')
    key=state/'ssh_key'
    if not key.exists():run(['ssh-keygen','-q','-t','ed25519','-N','','-C','eufy-installer','-f',key])
    require(not key.is_symlink() and key.stat().st_uid==os.getuid() and not key.stat().st_mode&0o077,'Private SSH key permissions invalid.')
    public=run(['ssh-keygen','-y','-f',key]).decode().strip()
    require(public.startswith('ssh-ed25519 ') and len(public.split())>=2,'Unexpected SSH key type.')
    public=' '.join(public.split()[:2])
    out=Path(tempfile.mkdtemp(prefix='build-',dir=state))
    print('Building firmware: preparing the verified sources…',flush=True)
    extract_archive(cache/ZIG_ARCHIVE,out)
    extract_archive(cache/'dropbear-2026.94.tar.bz2',out)
    zig=host.zig_path(out);drop=out/'dropbear-2026.94'
    shutil.copyfile(HERE/'assets/localoptions.h',drop/'localoptions.h')
    source=drop/'src/common-session.c';body=source.read_text()
    old='\tses.authstate.pw_dir = m_strdup(pw->pw_dir);'
    require(body.count(old)==1,'Dropbear source layout changed.')
    source.write_text(body.replace(old,'\tses.authstate.pw_dir = m_strdup(pw->pw_uid == 0 ? "/userdata/eufy-diagnostic" : pw->pw_dir);'))
    # Compiler paths may contain spaces; use wrapper scripts rather than a shell-split path.
    import shlex
    cc=out/'cc';cc.write_text('#!/bin/sh\nexec '+shlex.quote(str(zig))+' cc -target mipsel-linux.3.10-musleabi -mcpu=mips32r2 -msoft-float "$@"\n');cc.chmod(0o700)
    for name in ('ar','ranlib'):
        w=out/name;w.write_text('#!/bin/sh\nexec '+shlex.quote(str(zig))+' '+name+' "$@"\n');w.chmod(0o700)
    env=dict(os.environ,CC=shlex.quote(str(cc)),AR=shlex.quote(str(out/'ar')),RANLIB=shlex.quote(str(out/'ranlib')),
             CFLAGS='-Os',LDFLAGS='-static -Wl,--build-id=none -Wl,-s',SOURCE_DATE_EPOCH='1784813578')
    with progress('Building firmware: compiling independent SSH access'):
        run(['./configure','--host=mipsel-linux-musl','--enable-static','--disable-zlib','--disable-lastlog','--disable-utmp','--disable-utmpx','--disable-wtmp','--disable-wtmpx'],cwd=drop,env=env)
        run(['make','-j4','PROGRAMS=dropbear dropbearkey','MULTI=1'],cwd=drop,env=env,timeout=600)
    require(sha(drop/'dropbearmulti')=='5105fbeeaee67615c0b2e961b2579c80446abb38a824c77873ec94b173cc402e','SSH build differs from the previously emulated key-only binary.')
    tree=out/'appfs';run(['unsquashfs','-no-progress','-d',tree,vendor/'appfs.img'],umask=0)
    before=inventory(tree)
    sys.path.insert(0,str(DIAG))
    from streaming_profile import STOCK_SHA, profile, header, launcher_header
    # Every profile also carries the Home sender's positive socket-ready branch.
    sys.path.insert(0,str(DIAG.parent/'research'))
    from home_sender_ready_profile import compose
    profile=lambda stock,quality='detail',fps=25: compose(stock,quality,fps)
    require(sha(tree/'bin/home_security')==STOCK_SHA,'Wrong stock executable.')
    rows,_=profile((tree/'bin/home_security').read_bytes())
    from update_policy import validate, install_assets, boot_guard
    updater_rows=validate((tree/'bin/home_security').read_bytes())
    (out/'streaming_profile.h').write_text(header(rows))
    balanced_rows,_=profile((tree/'bin/home_security').read_bytes(),'balanced')
    (out/'streaming_balanced.h').write_text(header(balanced_rows,'balanced'))
    detail20_rows,_=profile((tree/'bin/home_security').read_bytes(),'detail',20)
    balanced20_rows,_=profile((tree/'bin/home_security').read_bytes(),'balanced',20)
    (out/'streaming_launch_profiles.h').write_text(launcher_header(rows,balanced_rows,detail20_rows,balanced20_rows))
    from jpeg_native import header as jpeg_header
    (out/'jpeg_native.h').write_text(jpeg_header((tree/'bin/home_security').read_bytes()))
    diagnostic=tree/'diagnostic';diagnostic.mkdir(mode=0o755);diagnostic.chmod(0o755)
    shutil.copyfile(drop/'dropbearmulti',diagnostic/'dropbearmulti')
    shutil.copyfile(drop/'LICENSE',diagnostic/'DROPBEAR-LICENSE')
    shutil.copyfile(HERE/'assets/start-ssh.sh',diagnostic/'start-ssh.sh')
    (diagnostic/'authorized_keys').write_text(public+'\n')
    (diagnostic/'restore-domain.sh').write_text(restore_script(target['cloud_domain'],network['server_url']) if 'server_url' in network else '#!/bin/sh\n# Pinned SSH update never redirects the cloud domain.\nexit 0\n')
    key_id=hashlib.sha256(public.encode()).hexdigest()[:24]
    (diagnostic/'bootstrap.sh').write_text(bootstrap_script(key_id, preserve=target.get('transport')=='pinned-ssh'))
    for p in diagnostic.iterdir():p.chmod(0o755 if p.name in ('dropbearmulti','start-ssh.sh','restore-domain.sh','bootstrap.sh') else 0o644)
    for name in ('dropbear','dropbearkey'):
        link=diagnostic/name;link.symlink_to('dropbearmulti');host.chmod_link(link)
    run(['sh','-n',diagnostic/'restore-domain.sh'])
    package=tree/'streaming-v1';package.mkdir(mode=0o755);package.chmod(0o755)
    print('Building firmware: compiling streaming and recovery components…',flush=True)
    compiler=[zig,'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float','-static','-Os','-Wall','-Wextra','-Werror','-Wl,--build-id=none','-s','-I',out,'-I',HERE/'assets','-DUPDATE_GUARD_HEADER="updater_guard.h"']
    from homekit_refresh import validate as validate_hap_refresh
    validate_hap_refresh((tree/'bin/home_security').read_bytes())
    compiler+=['-DHAP_REFRESH_HEADER="homekit_refresh.h"']
    from pairing import validate as validate_pairing
    validate_pairing((tree/'bin/home_security').read_bytes())
    compiler+=['-DPAIRING_HEADER="homekit_pairing_words.h"']
    compiler+=['-DAUDIO_STREAM_MODULE_PATH="/system/streaming-v1/audio-dispatch48.so"']
    from build_home_sender_owned import build as build_owned
    owned_report=build_owned(zig,out/'home-owned-sender',tree/'bin/home_security',unlocked_readiness=True)
    # Its guards expect stock code, and the profile is applied first: a profile word inside them stops start-up.
    from build_home_sender_owned import REGIONS as owned_regions
    require(not any(lo<=r['address']<hi for r in rows for lo,hi in owned_regions),'Streaming profile conflicts with the Home sender guards.')
    shutil.copyfile(out/'home-owned-sender/home-sender-owned.so',package/'home-sender-owned.so')
    (package/'home-sender-owned.so').chmod(0o644)
    compiler+=['-DHOME_SENDER_OWNED_TRIAL=2']
    from build_audio_residency import build as build_residency
    residency_report=build_residency(zig,out/'audio-residency')
    shutil.copyfile(out/'audio-residency/audio-residency.so',package/'audio-residency.so')
    (package/'audio-residency.so').chmod(0o644)
    from build_capture_time_module import build as build_capture
    capture_module,capture_report=build_capture(tree/'bin/home_security',out/'capture',zig)
    shutil.copyfile(capture_module,package/'capture-time-v2.so');(package/'capture-time-v2.so').chmod(0o644)
    # steady20's source-2 snapshot route; the IVS consumer and stock JPEG route stay.
    from build_jpeg_source2 import build as build_jpeg_source2
    jpeg_report=build_jpeg_source2(tree/'bin/home_security',out/'jpeg-source2',zig)
    shutil.copyfile(out/'jpeg-source2/jpeg-source2.so',package/'jpeg-source2.so')
    (package/'jpeg-source2.so').chmod(0o644)
    # The released-buffer cache did not improve native CPU or cadence. Keep
    # its research builder, but omit the inactive module, inspector and trial
    # marker from firmware. Boot admission rejects an old private request
    # without that marker; normal motion detection is unaffected.
    (package/'capture-version').write_text('2\n');(package/'capture-version').chmod(0o644)
    (package/'capture-policy-version').write_text('1\n');(package/'capture-policy-version').chmod(0o644)
    shutil.copyfile(DIAG/'capture_policy.sh',package/'capture-policy.sh');(package/'capture-policy.sh').chmod(0o755)
    run(['sh','-n',package/'capture-policy.sh'])
    run(compiler+['-Oz','-flto','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I',out/'capture','-DCAPTURE_TIMING=1','-DMULTI_PROFILE_HEADER="streaming_launch_profiles.h"','-DJPEG_NATIVE_HEADER="jpeg_native.h"',DIAG/'streaming_launch.c','-o',package/'streaming-launch'])
    (package/'streaming-launch').chmod(0o755)
    (package/'streaming-launch-balanced').symlink_to('streaming-launch')
    host.chmod_link(package/'streaming-launch-balanced')
    (package/'streaming-boot-state').symlink_to('camera-load')
    host.chmod_link(package/'streaming-boot-state')
    (package/'streaming-boot-state-balanced').symlink_to('streaming-boot-state')
    host.chmod_link(package/'streaming-boot-state-balanced')
    for stem in ('streaming-launch','streaming-boot-state'):
        for suffix in ('-fps20','-balanced-fps20'):
            (package/(stem+suffix)).symlink_to(stem)
            host.chmod_link(package/(stem+suffix))
    # These short-lived control/inspection utilities are outside media callbacks.
    # Optimize their static linking for space, preserving the flash reserve.
    control_compiler=compiler+['-Oz','-flto','-ffunction-sections','-fdata-sections','-Wl,--gc-sections']
    for source,name in [('audio_pcm_route.c','audio-pcm-route'),('camera_load.c','camera-load')]:
        # Share the static scanner/libc with the existing read-only utility.
        extra=['-DSTREAMING_BOOT_STATE_ENTRY','-DHOMEKIT_OBSERVE_ENTRY','-DPROFILE_COMPACT',
               '-DJPEG_SOURCE2_INSPECTOR','-I',out/'jpeg-source2',DIAG/'jpeg_source2_inspect.c',
               '-DMULTI_PROFILE_HEADER="streaming_launch_profiles.h"','-DJPEG_NATIVE_HEADER="jpeg_native.h"',
               DIAG/'streaming_boot_state.c',DIAG/'homekit_observe.c'] if name=='camera-load' else []
        run(control_compiler+extra+[DIAG/source,'-o',package/name]);(package/name).chmod(0o755)
    (package/'homekit-observe').symlink_to('camera-load')
    host.chmod_link(package/'homekit-observe')
    run(control_compiler+[DIAG/'flash_readback_paced.c','-o',package/'flash-readback']);(package/'flash-readback').chmod(0o755)
    run(control_compiler+['-DCLOCK_CHILD_ENTRY',HERE/'assets/time_probe.c',HERE/'assets/clock_child.c','-o',package/'time-probe']);(package/'time-probe').chmod(0o755)
    (package/'clock-child').symlink_to('time-probe')
    host.chmod_link(package/'clock-child')
    from clock_build import build as build_clock
    with progress('Building firmware: compiling local timekeeping'):
        build_clock(cache,out,package,zig)
    (package/'homekit-refresh-version').write_text('1\n');(package/'homekit-refresh-version').chmod(0o644)
    (package/'quality-version').write_text('1\n');(package/'quality-version').chmod(0o644)
    lib=tree/'lib/libfdk-aac.so.2.0.0'
    require(hashlib.md5(lib.read_bytes()).hexdigest()=='215008b7b0886823a00f52c4985908c9','Unexpected codec library.')
    module=package/'rtsp_pcm_lc_v2.so'
    run([zig,'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float','-shared','-fPIC','-nostdlib','-Os','-Wall','-Wextra','-Werror','-Wl,--build-id=none','-isystem',cache/'fdk-headers',DIAG/'rtsp_pcm_lc.c',lib,'-o',module])
    require(sha(module)==PCM_SHA,'Audio module differs from the reviewed build.');module.chmod(0o644)
    shutil.copyfile(DIAG/'streaming_boot.sh',package/'boot.sh');(package/'boot.sh').chmod(0o755)
    from recording_build import install as install_recording
    install_recording(package,zig,compiler,cache/'fdk-headers',lib,stock=tree/'bin/home_security',work=out)
    from rtsp_auth_policy import patch as patch_rtsp_auth, STOCK_SHA as RTSP_STOCK_SHA
    push=tree/'bin/pushMuxer'
    push.write_bytes(patch_rtsp_auth(push.read_bytes()))
    (package/'rtsp-auth-version').write_text('1\n');(package/'rtsp-auth-version').chmod(0o644)
    from build_rtsp_startup_auth import build as build_startup_auth
    auth_report=build_startup_auth(zig,push,out/'rtsp-startup-auth')
    shutil.copyfile(out/'rtsp-startup-auth/rtsp-startup-auth.so',package/'rtsp-startup-auth.so')
    (package/'rtsp-startup-auth.so').chmod(0o644)
    install_assets(package)
    from cloud_policy import install as install_cloud_policy, boot_hook as cloud_boot_hook
    install_cloud_policy(tree,package)
    # Preserve the vendor module in flash. The optional loader constructs its
    # exact two-word correction in RAM only after consuming a one-boot request.
    from audio_driver_policy import patch as patch_audio_driver, boot_script as audio_driver_boot
    driver=tree/'lib/audio.ko'
    driver_candidate=patch_audio_driver(driver.read_bytes())
    shutil.copyfile(DIAG/'tuning_profile.sh',package/'tuning-profile.sh')
    (package/'tuning-profile.sh').chmod(0o755)
    run(['sh','-n',package/'tuning-profile.sh'])
    shutil.copyfile(DIAG/'boot_retry.sh',package/'boot-retry.sh')
    (package/'boot-retry.sh').chmod(0o755)
    run(['sh','-n',package/'boot-retry.sh'])
    (package/'tuning-profile-version').write_text('1\n')
    (package/'tuning-profile-version').chmod(0o644)
    driver_gate=package/'audio-driver-boot.sh'
    driver_gate.write_text(audio_driver_boot((DIAG/'audio_driver_boot.sh').read_text()))
    driver_gate.chmod(0o755);run(['sh','-n',driver_gate])
    (package/'audio-driver-trial-version').write_text('1\n')
    (package/'audio-driver-trial-version').chmod(0o644)
    sensor_init=tree/'init/sc3235_up.sh';sensor_body=sensor_init.read_text()
    require(sensor_body.count('\ninsmod /usr/lib/audio.ko\n')==1,'Unexpected vendor audio loader.')
    sensor_init.write_text(sensor_body.replace('\ninsmod /usr/lib/audio.ko\n',
        '\n/system/streaming-v1/audio-driver-boot.sh\n'))
    run(['sh','-n',sensor_init])
    shutil.copyfile(HERE/'assets/onvif_boot.sh',package/'onvif.sh');(package/'onvif.sh').chmod(0o755)
    (package/'onvif-version').write_text('1\n');(package/'onvif-version').chmod(0o644)
    from vendor_log import redirect as redirect_vendor_logs
    redirect_vendor_logs(tree)
    # The image has no room to spare; comment-only lines in our scripts can go.
    from shell_strip import strip_script
    for parent in (package,diagnostic):
        for script in sorted(parent.glob('*.sh')):
            if script.is_symlink() or not script.is_file():continue
            mode=script.stat().st_mode;script.write_text(strip_script(script.read_text()));script.chmod(mode)
            run(['sh','-n',script])
    names=[p.name for p in sorted(package.iterdir())]+['../bin/pushMuxer','../lib/libfdk-aac.so.2.0.0','../lib/audio.ko','../init/sc3235_up.sh','../zx_log.conf','../stream_log.conf']
    (package/'manifest.md5').write_text(''.join(hashlib.md5((package/name).read_bytes()).hexdigest()+'  '+name+'\n' for name in names));(package/'manifest.md5').chmod(0o644)
    init=tree/'init/app_init.sh';body=init.read_text()
    replacements={'/system/bin/pushMuxer &':'if /system/diagnostic/bootstrap.sh >> /tmp/eufy-streaming-boot.log 2>&1; then\n    /system/streaming-v1/boot.sh prepare >> /tmp/eufy-streaming-boot.log 2>&1 || :\nfi\n/system/streaming-v1/boot.sh push &',
      '/system/bin/home_security &':'/system/diagnostic/restore-domain.sh >> /tmp/eufy-diagnostic-restore.log 2>&1 || :\n/system/diagnostic/start-ssh.sh >> /tmp/eufy-diagnostic-ssh.log 2>&1 &\n/system/streaming-v1/clock.sh >> /tmp/eufy-clock-boot.log 2>&1 &\n/system/streaming-v1/onvif.sh >/dev/null 2>&1 &\n/system/streaming-v1/boot.sh main &\n/system/streaming-v1/boot.sh check >> /tmp/eufy-streaming-boot.log 2>&1 &'}
    body=cloud_boot_hook(body)
    for old,new in replacements.items():require(body.count(old)==1,'Unexpected vendor startup script.');body=body.replace(old,new)
    body=boot_guard(body)
    init.write_text(body);run(['sh','-n',init]);run(['sh','-n',package/'boot.sh']);run(['sh','-n',package/'cloud.sh']);run(['sh','-n',diagnostic/'bootstrap.sh'])
    timestamp=struct.unpack_from('<I',(vendor/'appfs.img').read_bytes(),8)[0]
    for name,meta in before.items():os.utime(tree/name,(meta['mtime'],meta['mtime']),follow_symlinks=False)
    for parent in (diagnostic,package):
        for p in [parent,*parent.rglob('*')]:os.utime(p,(timestamp,timestamp),follow_symlinks=False)
    after=inventory(tree)
    changed=[p for p in before if before[p]!=after[p]]
    added=sorted(set(after)-set(before))
    require(changed==['bin/pushMuxer','init/app_init.sh','init/sc3235_up.sh','stream_log.conf','zx_log.conf'] and all(p in ('diagnostic','streaming-v1') or p.startswith(('diagnostic/','streaming-v1/')) for p in added),'Unexpected changes to vendor files.')
    image=out/'appfs.img'
    sort_file=out/'component-order.txt';sort_file.write_text(compression_order(tree))
    # Share the partial final blocks of large files in the existing fragment
    # table. Keep the native XZ codec, 128 KiB block/dictionary and file content.
    def squash(path):run(['mksquashfs',tree,path,'-noappend','-comp','xz','-b','131072','-force-uid','1000','-force-gid','1000','-tailends','-exports','-xattrs','-mkfs-time',str(timestamp),'-no-progress','-processors','1','-sort',sort_file])
    with progress('Building firmware: packing and checking reproducibility'):
        squash(image);squash(out/'repeat.img')
    require(sha(image)==sha(out/'repeat.img'),'Image rebuild was not reproducible.');(out/'repeat.img').unlink()
    require(image.stat().st_size<=0xe00000-512*1024,'Image has insufficient space in the known family partition.')
    print('Building firmware: verifying the extracted image…',flush=True)
    verified=out/'verified';run(['unsquashfs','-no-progress','-d',verified,image],umask=0);require(inventory(verified)==after,'Re-extraction mismatch.')
    report={'schema':1,'tuning_profile_version':1,'tuning_profile_default':'native','capture_priority_version':1,'storage_recovery_version':1,'recording_storage_wait_version':1,'video_codec_version':1,'video_codec_default':'h264','homekit_refresh_version':1,'recording_version':1,'recording_default':'native','audio_stream_version':3,'onvif_version':1,'control_version':2,'recovery_version':1,'quality_version':1,'network_boot_version':1,'time_probe_version':1,'clock_version':1,'capture_version':2,'capture_policy_version':1,'capture_default':'off','capture_module_sha256':capture_report['module_sha256'],'default_quality':'balanced','persistent_isolation_available':False,'updater_guard_words':len(updater_rows),'image':str(image),'sha256':sha(image),'bytes':image.stat().st_size,'profile_words':len(rows),
      'audio_driver_trial_version':1,'stock_audio_driver_sha256':sha(driver),
      'audio_cursor_module_sha256':sha(package/'audio-capture-cursor.so'),
      'compression_order_version':2,'fragment_tail_packing':True,'audio_dispatch_lto':True,
      'trial_audio_driver_sha256':hashlib.sha256(driver_candidate).hexdigest(),
      'kernel':str(vendor/'uImage'),'kernel_sha256':sha(vendor/'uImage'),'stock_appfs':str(vendor/'appfs.img'),
      'source_stock_sha256':VENDOR['appfs.img'][2],'profile_enabled_by_default':False,'reproducible':True,'reextraction_verified':True,
      'target_model':target['station_sn'][:6],'target_id_sha256':hashlib.sha256(target['station_sn'].encode()).hexdigest(),
      'server_url':network.get('server_url'),'restore_domain':target['cloud_domain'],'partition_size_source':'T8410 readback; target verification pending',
      'changed_vendor_files':changed,'stock_main_sha256':STOCK_SHA,'rtsp_auth_version':1,
      'rtsp_startup_auth_sha256':auth_report['module_sha256'],'stock_rtsp_sha256':RTSP_STOCK_SHA,'installed_rtsp_sha256':sha(push),
      'public_key_fingerprint':run(['ssh-keygen','-lf',state/'ssh_key.pub']).decode().strip(),
      'components':{p.name:sha(p) for p in package.iterdir()},'installed':False,
      'flash_readback':{'version':1,'sha256':sha(package/'flash-readback'),'md5':hashlib.md5((package/'flash-readback').read_bytes()).hexdigest()}}
    require(snapshot()==sources,'Firmware sources changed during the build. Rebuild before installation.')
    # Receipt fields for the standard features, as earlier builds recorded them.
    report.update(audio_residency_version=1,audio_residency_sha256=residency_report['sha256'],
                  mp4_clean_cache_version=1,home_positive_ready_version=1,
                  home_owned_sender_version=2,home_owned_sender_sha256=owned_report['sha256'])
    report['jpeg_source2_module_sha256']=jpeg_report['module_sha256']
    report['sources']=sources
    save(state/'build.json',report)
    from guide import say
    say(f"Firmware ready ({report['bytes']/1048576:.2f} MiB). Reproducible build and extracted contents verified.\nNo firmware has been installed.",
        f"✓ Firmware built for this camera ({report['bytes']/1048576:.2f} MiB) and checked. Nothing installed yet.")
