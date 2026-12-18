#!/usr/bin/env python3
"""Install and manage Eufy cameras. Local controls use pinned SSH without cloud login."""
import argparse
import json
import os
from pathlib import Path
import sys
from common import Stop
import control
import host
import usb_recovery


def main():
    os.umask(0o077)
    p=argparse.ArgumentParser(prog='eufyctl',description=__doc__)
    p.add_argument('--config-dir',type=Path,default=Path.home()/'.config/eufyctl')
    sub=p.add_subparsers(dest='command',required=True)
    install=sub.add_parser('install',help='Interactive owner-operated flashing and verification workflow')
    install_source=install.add_mutually_exclusive_group()
    install_source.add_argument('--state',type=Path,help='Resume an explicit private installation directory')
    install_source.add_argument('--resume',action='store_true',help='Choose a tracked installation to resume')
    install.add_argument('--name',help='Local camera name after installation (default: existing alias or model and suffix)')
    install.add_argument('--model',choices=['T8400P','T8410P'])
    install.add_argument('--camera-ip',help='Override the camera address supplied by the account')
    install.add_argument('--host-ip',help='Override the automatically selected local interface')
    install.add_argument('--show-password',action='store_true')
    install.add_argument('--remember',action='store_true',help='Keep the cloud login session in '+host.KEYSTORE+'; never save the password')
    install.add_argument('--account',help='Named sign-in profile (default: previous profile or default)')
    install.add_argument('--validate',action='store_true',help='Include extended decoding and guided Home/recording playback validation')
    install.add_argument('--preflight-only',action='store_true',help='Login, build and no-firmware probe only; stop before flashing')
    update=sub.add_parser('update',help='Update an enrolled rooted camera over SSH; no SYNC or cloud login')
    update.add_argument('camera');update.add_argument('--state',type=Path)
    update.add_argument('--installation-state',type=Path,help='Original verified installation directory')
    update.add_argument('--prepare-only',action='store_true',help='Build and verify local files; do not stage files or pause recording')
    setup_parser=sub.add_parser('setup',help='Apply the recommended settings in the order they need')
    setup_parser.add_argument('camera');setup_parser.add_argument('--apply',action='store_true',help='Set them; restarts the camera once or twice')
    uninstall=sub.add_parser('uninstall',help='Return an installed camera to Eufy stock firmware over SSH')
    uninstall.add_argument('camera')
    uninstall.add_argument('--prepare-only',action='store_true',help='Build and check the stock files; do not touch the camera')
    uninstall.add_argument('--from-fallback',metavar='BOOT',help='Restore stock from this inspected start-up fallback boot')
    update.add_argument('--inspected-boot',metavar='BOOT',help='Resume verification on this boot after an inspected reboot that followed the update reboot')
    update.add_argument('--supersede-failed',metavar='BOOT',help='Close an update whose installed image failed start-up, on this inspected fallback boot; the record is kept')
    update.add_argument('--from-fallback',metavar='BOOT',help='Start a new update from this inspected start-up fallback boot')
    cleanup=sub.add_parser('cleanup',help='Remove obsolete verified SD installer payloads; preserve recordings and local recovery copies')
    cleanup.add_argument('camera');cleanup.add_argument('--dry-run',action='store_true',help='Preview eligible payloads without deleting files')
    cleanup.add_argument('--state-root',type=Path,action='append',default=[],help='Also search this private parent directory for completed update sessions')
    cleanup.add_argument('--json',action='store_true')
    update_status=sub.add_parser('update-status',help='Inspect saved update progress without connecting to the camera')
    update_status.add_argument('camera');update_status.add_argument('--state',type=Path)
    update_status.add_argument('--json',action='store_true',help='Print structured output')
    progress=sub.add_parser('install-status',help='Inspect saved installation checkpoints without camera contact')
    progress.add_argument('--state',type=Path,required=True)
    progress.add_argument('--json',action='store_true',help='Print detailed structured checkpoints')
    listing=sub.add_parser('list',help='List saved cameras; no camera contact')
    listing.add_argument('--json',action='store_true',help='Print structured output')
    auth=sub.add_parser('auth',help='Inspect or forget an opt-in saved login session')
    auth.add_argument('action',choices=['status','forget']);auth.add_argument('--account',default='default')
    usb=sub.add_parser('usb',help='Boot-ROM recovery preparation and backups; no flash writes')
    usb.add_argument('--tool-dir',type=Path,default=usb_recovery.DEFAULT_TOOLS)
    usub=usb.add_subparsers(dest='action',required=True)
    usub.add_parser('detect',help='Read OS USB inventory without uploading a probe')
    usub.add_parser('prepare',help='Build the pinned host tool; no camera contact')
    boot=usub.add_parser('bootstrap',help='Load recovery code into RAM; flash is untouched')
    boot.add_argument('--apply',action='store_true')
    for action in ('backup','verify-backup'):
        q=usub.add_parser(action);q.add_argument('--output',type=Path,required=True)
    enroll=sub.add_parser('enroll',help='Bind a name to an already-rooted, trusted camera')
    enroll.add_argument('camera');enroll.add_argument('--host',required=True)
    enroll.add_argument('--key',type=Path,required=True);enroll.add_argument('--known-hosts',type=Path,required=True)
    enroll.add_argument('--port',type=int,default=2222)
    status=sub.add_parser('status',help='Show camera configuration and running services');status.add_argument('camera')
    status.add_argument('--json',action='store_true',help='Print detailed structured output')
    clock=sub.add_parser('clock',help='Inspect the camera clock and configure local-only timekeeping')
    clock.add_argument('camera')
    clock.add_argument('action',nargs='?',default='status',choices=['status','probe','configure','disable','set'])
    clock.add_argument('--server',help='Probe this private LAN IPv4 NTP server from the camera; no DNS or clock changes')
    clock.add_argument('--seconds',type=int,default=5,help='NTP probe deadline (1..30 seconds)')
    clock.add_argument('--apply',action='store_true',help='Save or disable the local-only time source; configuration starts after the next normal boot')
    rtsp=sub.add_parser('rtsp',help='Inspect or configure RTSP; credentials hidden by default')
    rtsp.add_argument('camera');rtsp.add_argument('--reveal',action='store_true')
    rtsp.add_argument('action',nargs='?',default='status',choices=['status','enable','disable','rotate','recover'])
    rtsp.add_argument('--apply',action='store_true',help='Save local RTSP settings; effective after a normal reboot')
    rtsp.add_argument('--username',help='RTSP username for enable or rotate')
    rtsp.add_argument('--password-stdin',action='store_true',help='Read a new RTSP password from stdin, never from command arguments')
    rtsp.add_argument('--url-only',action='store_true')
    motion=sub.add_parser('motion',help='Inspect or save basic motion detection without the Eufy app')
    motion.add_argument('camera');motion.add_argument('action',nargs='?',default='status',choices=['status','enable','disable','recover'])
    motion.add_argument('--apply',action='store_true',help='Save motion settings for the next normal reboot')
    osd=sub.add_parser('osd',help='Inspect or save the timestamp overlay setting')
    osd.add_argument('camera');osd.add_argument('action',nargs='?',default='status',choices=['status','on','off','recover'])
    osd.add_argument('--logo',action='store_true',help='With on: show the Eufy logo as well as the timestamp')
    osd.add_argument('--apply',action='store_true',help='Save the overlay setting for the next normal reboot')
    res=sub.add_parser('resolution',help='Inspect or save the RTSP and SD resolution: 1080p or 2K (2304×1296)',
                       epilog='2K here needs HomeKit at 1080p (quality CAMERA balanced): the camera has video memory for one 2K stream.')
    res.add_argument('camera');res.add_argument('action',nargs='?',default='status',choices=['status','1080p','2k'])
    res.add_argument('--bitrate',type=int,help='With 2k: kbps, 1000 to 2000 in hundreds (default 2000)')
    res.add_argument('--apply',action='store_true',help='Save the resolution for the next normal reboot')
    talk=sub.add_parser('talk',help='Inspect or save the HomeKit Talk setting')
    talk.add_argument('camera');talk.add_argument('action',nargs='?',default='status',choices=['status','on','off'])
    talk.add_argument('--apply',action='store_true',help='Save the Talk setting for the next normal reboot')
    pairing=sub.add_parser('pairing',help='Inspect or save how Home pairs: through the Eufy app, or directly',
                           epilog='direct lets Home pair with the code on the camera while it is bound to a Eufy account; the Eufy app is not needed.')
    pairing.add_argument('camera');pairing.add_argument('action',nargs='?',default='status',choices=['status','direct','eufy'])
    pairing.add_argument('--apply',action='store_true',help='Save the pairing setting for the next normal reboot')
    onvif=sub.add_parser('onvif',help='Inspect, trial, enable or disable optional ONVIF')
    onvif.add_argument('camera');onvif.add_argument('action',nargs='?',default='status',choices=['status','prepare','trial','enable','disable','refresh'])
    onvif.add_argument('--apply',action='store_true');onvif.add_argument('--seconds',type=int,default=300)
    onvif.add_argument('--json',action='store_true',help='Print detailed structured status')
    onvif.add_argument('--package',type=Path,help='Use a verified optional package build directory')
    mic=sub.add_parser('mic',help='Show or set the microphone level (T8410P with the pan and tilt package)')
    mic.add_argument('camera');mic.add_argument('level',nargs='?',help='0 to 100, or default')
    mic.add_argument('--apply',action='store_true',help='Change the camera');mic.add_argument('--json',action='store_true',help='Print structured output')
    ptz=sub.add_parser('ptz',help='Pan and tilt: move the lens, or add its buttons to Apple Home (T8410P)',
                       epilog='save, remove and goto take a position name; names takes four button names: left right up down; park takes on or off.')
    ptz.add_argument('camera');ptz.add_argument('action',nargs='?',default='status',choices=['status','enable','disable','left','right','up','down','stop','save','goto','remove','names','step','park','unpair'])
    ptz.add_argument('words',nargs='*',metavar='NAME',help='A position, four button names, or degrees');ptz.add_argument('--steps',type=int,default=1,help='With a direction: 1 to 12 steps')
    ptz.add_argument('--forget',action='store_true',help='With disable: also remove the Home pairing and saved positions')
    ptz.add_argument('--apply',action='store_true',help='Change the camera; moving the lens needs no --apply')
    ptz.add_argument('--json',action='store_true',help='Print structured output')
    restart=sub.add_parser('reboot',help='Normally reboot an enrolled camera and verify its new boot identity')
    restart.add_argument('camera');restart.add_argument('--apply',action='store_true')
    recording=sub.add_parser('recording',help='Inspect SD recording health and output format')
    recording.add_argument('camera');recording.add_argument('action',nargs='?',default='status',choices=['status','native','plain'])
    recording.add_argument('--apply',action='store_true')
    recording.add_argument('--clips',choices=['continuous','events'],help='With plain: record all the time, or only around motion')
    recording.add_argument('--retention',choices=['off','oldest'],help='With plain: stop when full, or delete oldest managed MP4 segments as needed')
    profile=sub.add_parser('profile',help='Inspect or save the persistent streaming configuration')
    profile.add_argument('camera');profile.add_argument('action',nargs='?',default='status',choices=['status','steady20','off','retry'],help='steady20: retain tested tuning; off: disable tuning; retry: explicitly retry a failed boot')
    profile.add_argument('--apply',action='store_true',help='Save for the next normal reboot; leave live streams running')
    quality=sub.add_parser('quality',help='Select HomeKit video for the next normal boot: balanced (1080p) or detail (2K, 2304×1296)',
                           epilog='detail needs RTSP and SD at 1080p (resolution CAMERA 1080p): the camera has video memory for one 2K stream.')
    quality.add_argument('camera');quality.add_argument('action',nargs='?',default='status',choices=['status','balanced','detail'],
                         help='balanced: HomeKit at 1080p; detail: HomeKit at 2304×1296')
    quality.add_argument('--apply',action='store_true',help='Save the profile for the next normal reboot')
    codec=sub.add_parser('codec',help='Select H.264 or H.265 for RTSP and plain MP4 on the next boot')
    codec.add_argument('camera');codec.add_argument('action',nargs='?',default='status',choices=['status','h264','h265'])
    codec.add_argument('--apply',action='store_true')
    codec.add_argument('--json',action='store_true')
    timing=sub.add_parser('timing',help='Inspect timing, try correction or retain a verified RTSP trial')
    timing.add_argument('camera');timing.add_argument('action',nargs='?',default='status',choices=['status','rtsp','video','cancel','persist','off'],help='rtsp/video: one-boot trial; persist: retain verified RTSP timing; off: disable future timing; cancel: cancel pending trial')
    timing.add_argument('--apply',action='store_true',help='Save timing settings for the next normal boot')
    check=sub.add_parser('check',help='Decode RTSP and measure media frame timing without saving footage')
    check.add_argument('camera');check.add_argument('--seconds',type=int,default=90)
    check.add_argument('--json',action='store_true',help='Print the full measurement')
    footage=sub.add_parser('footage',help='List MP4 clips on the SD card or download them; nothing on the camera changes')
    footage.add_argument('camera');footage.add_argument('action',nargs='?',default='list',choices=['list','get'])
    footage.add_argument('--since',help='Start time: 14:30, 2026-11-25 or "2026-11-25 14:30" (camera local time; default: today 00:00)')
    footage.add_argument('--until',help='End time, same forms (default: now)')
    footage.add_argument('--folder',choices=['events','continuous'],help='Only motion clips (Camera00) or continuous clips (video/continue)')
    footage.add_argument('--name',action='append',default=[],help='A clip name such as 20261125143000.mp4; repeat for more')
    footage.add_argument('--output',type=Path,default=host.downloads()/'eufy-footage',help='Download folder (get); a subfolder per camera is used')
    footage.add_argument('--json',action='store_true',help='Print structured output')
    for name,choices in [('network',['status','local-only','boot-trial','online','confirm']),('updater',['status','disable','enable']),('cloud',['status','disable','enable'])]:
        q=sub.add_parser(name,help={'network':'Inspect internet access or run a bounded isolation trial',
                                  'updater':'Inspect or configure the Eufy firmware updater',
                                  'cloud':"Inspect or configure the camera's use of Eufy cloud host names"}[name])
        q.add_argument('camera');q.add_argument('action',choices=choices,nargs='?',default='status')
        q.add_argument('--apply',action='store_true',help='Execute the displayed configuration change')
        if name=='network':q.add_argument('--seconds',type=int,help='Automatic rollback: live trial 60..600 seconds (default 180); boot trial 180..600 (default 600, including startup)')
    readable_status=('rtsp','motion','osd','talk','pairing','resolution','quality','network','updater','cloud','recording','timing','clock','profile')
    for name in readable_status:
        sub.choices[name].add_argument('--json',action='store_true',help='Print structured status output')
    a=p.parse_args()
    if a.command=='install':
        from wizard import wizard
        try:wizard(a)
        except KeyboardInterrupt:raise Stop('Installation interrupted. If an update has started, keep power connected. Resume the same installation session to check its saved progress.') from None
        return
    if a.command=='update':
        from root_update import run
        try:run(a)
        except KeyboardInterrupt:raise Stop('Update monitoring interrupted. Keep power connected; resume the printed session. Do not start another update.') from None
        return
    if a.command=='setup':
        from setup_flow import setup
        setup(a);return
    if a.command=='uninstall':
        from root_update import uninstall
        try:uninstall(a)
        except KeyboardInterrupt:raise Stop('Uninstall monitoring interrupted. Keep power connected; the camera may be restarting on stock firmware.') from None
        return
    if a.command=='cleanup':
        from update_cleanup import run
        run(a);return
    if a.command=='update-status':
        from update_status import describe
        from display import render
        result=describe(a.config_dir,a.camera,a.state)
        print(json.dumps(result,indent=2) if a.json else render('update-status',result))
        return
    if a.command=='auth':
        import subprocess
        from common import HERE, require
        require(subprocess.run(['node',str(HERE/'credentials.js'),a.action,a.account],env=host.node_environment()).returncode==0,
                'Saved sign-in operation did not complete. No camera commands sent.')
        return
    if a.command=='install-status':
        from common import private_dir
        from installation_status import describe
        from display import render
        result=describe(private_dir(a.state),a.config_dir)
        print(json.dumps(result,indent=2) if a.json else render('install-status',result));return
    if a.command=='footage':
        import footage
        from common import lock
        from display import render
        root=control.directory(a.config_dir)
        with lock(root):t=control.target_load(root,a.camera)
        selection=dict(folder=a.folder,since=a.since,until=a.until,names=a.name)
        result=(footage.download(t,control.ssh,a.camera,a.output,**selection) if a.action=='get'
                else dict(footage.listing(t,control.ssh,**selection),camera=a.camera))
        print(json.dumps(result,indent=2) if a.json else render('footage-'+a.action,result))
        return
    result=usb_recovery.dispatch(a) if a.command=='usb' else control.dispatch(a)
    if a.command in ('status','list') and not a.json:
        from display import render
        print(render(a.command,result))
    elif a.command=='onvif' and a.action=='status' and not a.json:
        from display import render
        print(render('onvif',dict(result,camera=a.camera)))
    elif a.command=='mic' and not a.json:
        from microphone import render
        print(render(result,a.camera,a.apply))
    elif a.command=='ptz' and not a.json:
        from ptz import render
        print(render(result,a.camera,a.action,a.apply))
    elif a.command=='check' and not a.json:
        from display import render
        print(render('check',dict(result,camera=a.camera)))
    elif a.command in ('quality','motion','osd','talk','pairing','resolution','onvif') and a.action not in ('status','refresh') and not a.json and isinstance(result,dict):
        from display import render
        print(render(a.command+'-change',dict(result,camera=a.camera,action=a.action,apply=a.apply)))
    elif a.command=='onvif' and a.action=='refresh' and not a.json:
        if not result['persistent']:print('ONVIF startup is not enabled on '+a.camera+'; nothing to refresh.')
        elif result['camera_changes']:print('ONVIF package replaced. No firmware write or reboot. Check it with: ./eufyctl onvif '+a.camera)
        elif result['package_current']:print('The ONVIF package on '+a.camera+' is current. Nothing changed.')
        else:print('The ONVIF package on '+a.camera+' is older than this toolkit builds. Add --apply to replace it; no firmware write or reboot.')
    elif a.command in readable_status and a.action=='status' and not a.json and isinstance(result,dict):
        from display import render
        print(render(a.command,dict(result,camera=a.camera)))
    elif a.command=='updater' and not a.json:
        if result.get('configured'):print('Updater policy saved. Apply with: ./eufyctl reboot '+a.camera+' --apply')
        else:print({'disable':"Block Eufy's firmware updater from the next reboot",
                    'enable':"Let Eufy's firmware updater run from the next reboot; it can replace this firmware"}[a.action]+'. Add --apply to save.')
    elif a.command=='cloud' and not a.json:
        if result.get('configured'):print('Cloud name policy saved. Apply with: ./eufyctl reboot '+a.camera+' --apply')
        else:print({'disable':'Answer Eufy cloud host names on the camera so its requests fail at once',
                    'enable':'Let Eufy cloud host names resolve normally'}[a.action]+'. Add --apply to save.')
    elif a.command=='profile' and not a.json:
        descriptions={'steady20':'Save the steady 20 fps profile',
                      'off':'Disable the saved streaming profile',
                      'retry':'Retry the streaming profile after its previous failed boot'}
        if result['camera_changes']:
            print('Streaming profile saved. Apply with: ./eufyctl reboot '+a.camera+' --apply')
        else:print(descriptions[a.action]+'. Add --apply to save.')
    elif a.command=='timing' and not a.json:
        names={'rtsp':'RTSP / SD timing','video':'RTSP / SD and HomeKit timing'}
        if a.action=='cancel':
            print('Pending timing trial cancelled.' if result['camera_changes'] else 'Cancel the pending timing trial. Add --apply to save.')
        elif result['camera_changes']:
            message=('Saved timing for future boots, applying to '+result.get('applies_to','RTSP and SD recording')+'.' if a.action=='persist' else
                     'Saved timing off for future boots.' if a.action=='off' else
                     'Scheduled a one-boot '+names[a.action]+' trial.')
            print(message+' Apply with: ./eufyctl reboot '+a.camera+' --apply')
        else:
            message=('Retain verified timing across boots, applying to '+result.get('applies_to','RTSP and SD recording')+'.' if a.action=='persist' else
                     'Disable timing on future boots.' if a.action=='off' else
                     'Try '+names[a.action]+' for one boot.')
            print(message+' Add --apply to save.')
    elif a.command=='codec' and not a.json:
        if a.action=='status':
            print(a.camera+' — RTSP / plain MP4 codec')
            print('Configured: '+result['configured'].upper()+'; selected at boot: '+result['boot_selected'].upper())
            print('HomeKit: H.264')
            if not result['supported']:print('Selectable codecs require a firmware update.')
        elif result['camera_changes']:
            print('Saved '+result['codec'].upper()+'. Apply with: ./eufyctl reboot '+a.camera+' --apply')
        else:
            print('Select '+result['codec'].upper()+' for RTSP and plain MP4 on the next reboot. Add --apply to save.')
            if result['requires_plain_recording']:print('Requires plain MP4 recording mode.')
            if not result['supported']:print('Selectable codecs require a firmware update.')
    elif a.command=='recording' and not a.json:
        label='unencrypted MP4' if result['format']=='plain' else 'native Eufy recording'
        # With a next step, rebooting first would boot into the fallback that step clears.
        if result['camera_changes'] and result.get('next_step'):print('Saved '+label+'. Before rebooting:')
        elif result['camera_changes']:print('Saved '+label+'. Apply with: ./eufyctl reboot '+a.camera+' --apply')
        else:print('Select '+label+' for the next reboot. Add --apply to save this setting.')
        if result.get('retention')=='oldest':print('Retention: delete oldest managed MP4 segments when space is low. Existing flat and Eufy recordings are preserved.')
        elif result.get('retention')=='off':print('Retention: stop recording when space is low.')
        if result.get('clips')=='events':print('Clips: only around motion, in Camera00 on the card. Each starts about 5 s before the motion and ends 10 s after it.')
        elif result.get('clips')=='continuous':print('Clips: all the time, in video/continue on the card.')
        if result.get('next_step'):print(result['next_step'].replace('<camera>',a.camera))
        if result.get('changes'):
            print('With the vendor recorder this camera also changes:')
            for line in result['changes']:print('  - '+line)
    elif isinstance(result,str):print(result)
    else:print(json.dumps(result,indent=2))
    if a.command=='check' and result.get('passed') is not True:sys.exit(1)
    if a.command=='clock' and a.action=='probe' and result.get('valid_reply') is not True:sys.exit(1)

if __name__=='__main__':
    host.localize()
    try:main()
    except Stop as e:
        if not getattr(e,'shown',False):print(str(e),file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:print('Interrupted.',file=sys.stderr);sys.exit(130)
    except Exception as e:print('Stopped: '+type(e).__name__+'. Private diagnostics withheld.',file=sys.stderr);sys.exit(1)
