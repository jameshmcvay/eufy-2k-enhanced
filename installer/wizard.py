"""Interactive front door. Each stage holds its own exclusive session lock."""
import json
import shlex
import socket
import subprocess
import sys
import time
from common import HERE, Stop, require, new_state, private_dir, load, session, ipv4, camera_label, save

def resume_command(args,state):
    command=[str(HERE.parent/'eufyctl')]
    if getattr(args,'config_dir',None):command+=['--config-dir',str(args.config_dir)]
    command+=['install','--state',str(state)]
    for flag in ('name','account'):
        if getattr(args,flag,None):command+=['--'+flag,str(getattr(args,flag))]
    if getattr(args,'preflight_only',False):command+=['--preflight-only']
    if getattr(args,'remember',False):command+=['--remember']
    if getattr(args,'validate',False):command+=['--validate']
    return shlex.join(command)

def stage_failure(args,state,name):
    if (state/'install-attempt.json').exists():
        next_step='Keep camera power connected. Resume checks the recorded update; it will not send firmware again.'
    elif (state/'domain.json').exists() and load(state/'domain.json').get('restoration_required'):
        next_step='The original server address still needs restoration. Resume handles that first; wait for its SYNC prompt.'
    else:
        next_step='Resume this session to continue from the saved checkpoints.'
    return name+' did not complete. '+next_step+'\nResume:\n'+resume_command(args,state)

def finish_installation(args,state):
    from pathlib import Path
    from control import enroll_installation
    name=enroll_installation(state,getattr(args,'config_dir',Path.home()/'.config/eufyctl'),getattr(args,'name',None))
    print('Installation complete. Camera enrolled as '+name+'.\n'
          'Local controls are ready: ./eufyctl status '+name+'\n'
          'Keep the private installation directory; it contains your SSH key.',flush=True)

def validate_playback(state,stage):
    from prompts import confirm
    from device import identity
    stage('rtsp')
    receipt=load(state/'rtsp.json')
    require(confirm('Do Home live video and sound, and a new recorded clip with sound, all work?'),
            'Installation is retained. Home playback validation is still pending.')
    require(identity(state)==receipt['boot_id'],'Camera restarted during playback validation; repeat validation.')
    save(state/'playback-validation.json',{'boot_id':receipt['boot_id'],'owner_playback_verified':True,'time':time.time()})

def complete_streaming(args,state,stage):
    from device import homekit_paired
    from prompts import confirm
    extended=getattr(args,'validate',False)
    phase=load(state/'state.json').get('phase')
    if phase not in ('awaiting_playback','streaming_confirmation_prepared','normal_reboot_test_requested'):
        if not homekit_paired(state):
            print('Add this camera to Apple Home using its HomeKit code. For recording, select Stream & Allow Recording in Home.')
            try:input('Press Enter once the camera is paired: ')
            except EOFError:raise Stop('Firmware is installed. Pair the camera in Apple Home, then resume this installation to finish streaming setup.') from None
        print('Configuring authenticated RTSP, motion detection and streaming startup…',flush=True)
        stage('trial','--execute',*(() if extended else ('--automated',)))
    phase=load(state/'state.json').get('phase')
    if phase in ('streaming_confirmation_prepared','normal_reboot_test_requested'):
        # Resume the recorded confirmation; never ask for or invent new evidence.
        stage('confirm','--execute','--automated')
    elif extended:
        require(confirm('Do Home live video and sound, and a new recorded clip with sound, all work?'),
                'Playback remains unconfirmed. The trial retains stock fallback on the next reboot.')
        stage('confirm','--execute','--playback-confirmed')
    else:
        stage('confirm','--execute','--automated')
    finish_installation(args,state)

def wizard(args):
    from usb_recovery import awake
    with awake():
        return run_wizard(args)

def run_wizard(args):
    require(sys.stdin.isatty(),'Run the wizard in an interactive Terminal.')
    from eufy_installer import doctor
    doctor(verbose=False)
    from pathlib import Path
    from install_resume import choose,register
    registry=getattr(args,'config_dir',Path.home()/'.config/eufyctl')
    if getattr(args,'resume',False):
        state=choose(registry,args.model,include_completed=getattr(args,'validate',False),options=args)
    else:state=private_dir(args.state) if args.state else new_state()
    if getattr(args,'name',None):
        from control import alias
        alias(args.name)
    require(not (state/'root-update.json').exists(),
            'This is an SSH update session. Use eufyctl update with this --state directory; no installation was started.')
    print(f'Private installation session: {state}',flush=True)
    print('Resume command: '+resume_command(args,state),flush=True)
    account=getattr(args,'account',None) or (session(state).get('credential_account') if (state/'session.json').exists() else None) or 'default'
    login_options=['--account',account]
    if getattr(args,'remember',False):login_options+=['--remember']
    if args.model and (state/'session.json').exists():
        saved=session(state)
        require(saved['station_sn'][:6]==args.model,
                'This saved session belongs to '+camera_label(saved)+', not the requested model. Use the correct session; no camera commands sent.')
    def stage(name,*extra):
        # SSH recovery and Bluetooth restoration must not depend on reaching
        # the npm registry. Only authenticated cloud/P2P stages need the SDK.
        if name in ('login','probe','install') and not (HERE/'node_modules/eufy-security-client/package.json').exists():
            print('Installing pinned client dependencies…',flush=True)
            require(subprocess.run(['npm','ci','--ignore-scripts','--no-audit','--no-fund'],cwd=HERE).returncode==0,
                    'Dependency installation failed.\nResume:\n'+resume_command(args,state))
        cmd=[sys.executable,str(HERE/'eufy_installer.py'),name,'--state',str(state),*map(str,extra)]
        if subprocess.run(cmd).returncode!=0:raise Stop(stage_failure(args,state,name))
    # An expired cloud key does not prevent local readback, rollback or offline
    # builds. Refresh only immediately before an authenticated P2P operation.
    if not (state/'session.json').exists():
        extra=[]
        if args.model:extra+=['--model',args.model]
        if args.show_password:extra+=['--show-password']
        stage('login',*extra,*login_options)
    target=session(state)
    register(registry,state,target,args)
    label=camera_label(target)
    print('Selected camera: '+label,flush=True)
    phase=load(state/'state.json').get('phase')
    if phase=='confirmed':
        if getattr(args,'validate',False):validate_playback(state,stage)
        finish_installation(args,state);return
    preflight_only=getattr(args,'preflight_only',False)
    require(not (preflight_only and (state/'install-attempt.json').exists()),
            'A flash attempt already exists. Inspect install-status and resume verification; preflight-only cannot restart that attempt.')
    def restore_if_needed():
        if (state/'domain.json').exists() and load(state/'domain.json').get('restoration_required'):
            print('The original server address still needs restoration. No firmware will be sent in this step.')
            print('Preparing Bluetooth restoration. Wait for the “NOW press SYNC” instruction.',flush=True)
            stage('restore-domain','--execute')
            require(not load(state/'domain.json').get('restoration_required'),
                    'Restoration remains unresolved. Resume this same session before doing anything else.')
    def fresh_login():
        if session(state).get('dsk_expiration',0)<time.time()+180:
            print('The connection key expired or is nearly expired. Refreshing login for this same camera before proceeding.')
            extra=['--model',target['station_sn'][:6]]
            if args.show_password:extra+=['--show-password']
            stage('login',*extra,*login_options)
    if not (state/'install-attempt.json').exists():
        restore_if_needed()
        if not (state/'network.json').exists():
            suggested=target.get('cloud_ip','')
            try:camera=ipv4(getattr(args,'camera_ip',None) or suggested)
            except Stop:camera=ipv4(input('Camera LAN IP (not available from account): ').strip())
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
                s.connect((camera,32108));host=s.getsockname()[0] # Routing lookup only; sends no payload.
            host=ipv4(getattr(args,'host_ip',None) or host)
            print('Using camera '+camera+' through this Mac at '+host+'.',flush=True)
            stage('configure','--camera-ip',camera,'--host-ip',host)
        from build_sources import current
        if (not (state/'build.json').exists() or
                load(state/'build.json').get('recovery_version')!=1 or
                not current(load(state/'build.json'))):
            stage('prepare');stage('build')
        else:print('Reusing your saved build; checking its integrity.',flush=True)
        from installation_status import describe
        require(describe(state)['candidate']['recovery_checks_pass'],
                'Candidate integrity or target binding failed. Rebuild for this session before any Bluetooth change.')
        network=load(state/'network.json')
        if not network.get('ble_uuid') and network.get('ble_name_source')!='cloud_bt_mac':
            stage('discover')
        from workflow import binding
        probe=load(state/'probe.json') if (state/'probe.json').exists() else {}
        probe_fresh=(probe.get('binding')==binding(state) and probe.get('time',0)>time.time()-3600 and
                     probe.get('firmware_served') is False)
        if not probe_fresh:
            fresh_login()
            print('Preparing the camera connection. Wait for the “NOW press SYNC” instruction.',flush=True)
            stage('probe','--execute')
            restore_if_needed()
        else:print('Using the recent no-firmware probe for this exact camera and network configuration.')
        domain=load(state/'domain.json')
        require(not domain.get('restoration_required') and
                (domain.get('restoration_acknowledged') is True or domain.get('persistence_verified') is True),
                'Server restoration has not been acknowledged. Restore the original address before proceeding.')
        build=load(state/'build.json')
        print(f"Prepared: {label}, vendor {target['firmware']}.\n"
              f"Image SHA-256: {build['sha256']}\n"
              'This rewrites appfs plus the identical vendor kernel. Rootfs, bootloader and pairing partitions are excluded.\n'
              'The first boot uses stock streaming with key-only SSH. Full flash snapshots become possible only AFTER this first bootstrap.\n'
              'Keep power connected and confirm Eufy reports a healthy microSD card.\n'
              'This recovery revision still requires attended hardware validation on the selected model.')
        if preflight_only:
            print('Preflight complete. No firmware sent. Server restoration acknowledged; persistent readback awaits SSH.\n'
                  'When ready to install, run the resume command without --preflight-only.',flush=True)
            return
        from prompts import confirm_camera
        require(confirm_camera('Install firmware on',target,getattr(args,'name',None)),'Stopped before firmware dispatch.')
        fresh_login()
        print('Preparing installation. Wait for the “NOW press SYNC” instruction.',flush=True)
        stage('install','--execute')
    else:
        # Read back the outcome instead of replaying a possibly completed flash.
        stage('verify')
    complete_streaming(args,state,stage)
