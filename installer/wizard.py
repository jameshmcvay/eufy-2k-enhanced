"""Interactive front door. Each stage holds its own exclusive session lock."""
import json
import shlex
import socket
import subprocess
import sys
import time
from common import HERE, Stop, require, new_state, private_dir, load, session, ipv4, camera_label, save
import guide
import host as computer
from host import ping, command_name, WINDOWS, NAME as COMPUTER

RESTORE_TRIES = 3


def resume_command(args,state):
    command=[command_name() if WINDOWS else str(HERE.parent/'eufyctl')]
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
    guide.section(7)
    guide.done('Installed. In eufyctl this camera is called '+name+'.')
    from prompts import confirm
    import argparse
    from setup_flow import setup
    guide.note('\nRecommended settings: 2K for RTSP and SD, plain MP4, HEVC, 20 fps, Talk, ONVIF\n'
               "and Eufy's cloud off. A few minutes, with one or two restarts.")
    if confirm('Set them now?'):
        try:setup(argparse.Namespace(config_dir=getattr(args,'config_dir',None),camera=name,apply=True))
        except Stop as error:
            guide.note('✗ The recommended settings did not finish: '+str(error)+'\n'
                       '  The camera is installed and working. Try again with: ./eufyctl setup '+name+' --apply')
    else:guide.note('Set them later with: ./eufyctl setup '+name+' --apply')
    guide.note('\nNext: ./eufyctl status '+name+'\nLog and SSH key: '+str(state))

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
    guide.section(6,'RTSP with a password and motion detection, then one restart.')
    phase=load(state/'state.json').get('phase')
    if phase not in ('awaiting_playback','streaming_confirmation_prepared','normal_reboot_test_requested'):
        if not homekit_paired(state):
            guide.action('Add the camera in the Home app, with Stream & Allow Recording.')
            try:input(guide.PAD+'Press Enter once it is in Home. ');guide.settle(extra=1,manual=True)
            except EOFError:raise Stop('Firmware is installed. Pair the camera in Apple Home, then resume this installation to finish streaming setup.') from None
        guide.status('Setting up RTSP and motion detection…')
        stage('trial','--execute',*(() if extended else ('--automated',)))
    phase=load(state/'state.json').get('phase')
    guide.status('Restarting once to check it comes back by itself…')
    if phase in ('streaming_confirmation_prepared','normal_reboot_test_requested'):
        # Resume the recorded confirmation; never ask for or invent new evidence.
        stage('confirm','--execute','--automated')
    elif extended:
        require(confirm('Do Home live video and sound, and a new recorded clip with sound, all work?'),
                'Playback remains unconfirmed. The trial retains stock fallback on the next reboot.')
        stage('confirm','--execute','--playback-confirmed')
    else:
        stage('confirm','--execute','--automated')
    guide.done('Streaming works, also after a restart.')
    finish_installation(args,state)

def wizard(args):
    from usb_recovery import awake
    with awake():
        return run_wizard(args)

def welcome():
    guide.intro([guide.NAME+' installer','',
                 'For a T8400P or T8410P on Eufy firmware 2.3.2.4 or 2.3.2.6.',
                 'Have your Eufy login and stay next to the camera: you will press SYNC two or',
                 'three times. About 20 minutes. Nothing changes until you confirm in step 5.'])

def confirmation(label,target,build,name):
    guide.note('About 10 minutes, with two restarts.\nKeeps your Home pairing, Wi-Fi and recordings.\n'
               f'Undo any time with: ./eufyctl uninstall {name or "CAMERA"}\n\n')
    guide.detail(f'Camera: {label}, Eufy firmware {target["firmware"]}\n'
                 'Replaced: the app partition; the kernel is Eufy\'s own, written back unchanged.\n'
                 f'Image SHA-256: {build["sha256"]}')

def details_hotkey(flag):
    """Ctrl-T, the macOS status key, switches the full detail on and off without touching typed input."""
    import signal
    if not guide.pages() or not hasattr(signal,'SIGINFO'):return lambda:None
    def toggle(signum,frame):
        from pathlib import Path
        if Path(flag).exists():Path(flag).unlink();shown='Details off.'
        else:Path(flag).touch();shown='Details on. Ctrl-T hides them.'
        guide.aside(shown)
    previous=signal.signal(signal.SIGINFO,toggle)
    quiet=subprocess.run(['stty','-kerninfo'],stdin=sys.stdin,capture_output=True).returncode==0
    def restore():
        signal.signal(signal.SIGINFO,previous)
        if quiet:subprocess.run(['stty','kerninfo'],stdin=sys.stdin,capture_output=True)
    return restore

def wait_for_camera(state,settle=45,steady=5):
    """After the check the camera restarts its update service; ask for SYNC only once it is steady."""
    camera=load(state/'network.json')['camera_ip']
    guide.status('Waiting for the camera to be ready again…')
    started=time.monotonic();good=0
    while time.monotonic()-started<240:
        up=ping(camera)
        good=good+1 if up else 0
        if good>=steady and time.monotonic()-started>=settle:return
        time.sleep(2)

def run_wizard(args):
    # Stages started by the wizard inherit guided output; nothing else does.
    import os
    import tempfile
    names=('EUFY_GUIDE','EUFY_DETAIL_FLAG','EUFY_LOG')
    previous={k:os.environ.get(k) for k in names}
    flags=tempfile.mkdtemp(prefix='eufy-guide-')
    os.environ['EUFY_GUIDE']='1';os.environ['EUFY_DETAIL_FLAG']=os.path.join(flags,'details');os.environ.pop('EUFY_LOG',None)
    guide._page.update(current=0,camera=None,status=False)
    restore_keys=details_hotkey(os.environ['EUFY_DETAIL_FLAG'])
    try:return guided_wizard(args)
    except Stop as error:
        error.shown=guide.failure(str(error))
        raise
    finally:
        restore_keys()
        import shutil
        shutil.rmtree(flags,ignore_errors=True)
        for k,v in previous.items():
            if v is None:os.environ.pop(k,None)
            else:os.environ[k]=v

def guided_wizard(args):
    require(sys.stdin.isatty(),'Run the wizard in an interactive Terminal.')
    welcome()
    guide.section(1)
    from eufy_installer import doctor
    doctor(verbose=False)
    # An interrupted installation may be past the steps that use it.
    if not getattr(args,'resume',False) and not args.state:
        problem=computer.bluetooth_problem();require(problem is None,problem)
    guide.done('This '+COMPUTER+' has what it needs.')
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
    import os
    os.environ['EUFY_LOG']=str(state/'install.log')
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
            guide.step('Installing the pinned Eufy client libraries…')
            require(subprocess.run(['npm','ci','--ignore-scripts','--no-audit','--no-fund'],cwd=HERE).returncode==0,
                    'Dependency installation failed.\nResume:\n'+resume_command(args,state))
        cmd=[sys.executable,str(HERE/'eufy_installer.py'),name,'--state',str(state),*map(str,extra)]
        guide._end_status()
        if subprocess.run(cmd).returncode!=0:raise Stop(stage_failure(args,state,name))
    def get_ready():
        guide.status('Getting the camera\'s Bluetooth ready…')
    # An expired cloud key does not prevent local readback, rollback or offline
    # builds. Refresh only immediately before an authenticated P2P operation.
    guide.section(2,'Your password is not saved.')
    if not (state/'session.json').exists():
        extra=[]
        if args.model:extra+=['--model',args.model]
        if args.show_password:extra+=['--show-password']
        stage('login',*extra,*login_options)
    target=session(state)
    register(registry,state,target,args)
    label=camera_label(target)
    guide.camera(getattr(args,'name',None) or target['station_sn'][:6]+' …'+target['station_sn'][-4:])
    guide.done('Signed in. '+label+', Eufy firmware '+str(target.get('firmware'))+'.')
    phase=load(state/'state.json').get('phase')
    if phase=='confirmed':
        if getattr(args,'validate',False):validate_playback(state,stage)
        finish_installation(args,state);return
    preflight_only=getattr(args,'preflight_only',False)
    require(not (preflight_only and (state/'install-attempt.json').exists()),
            'A flash attempt already exists. Inspect install-status and resume verification; preflight-only cannot restart that attempt.')
    def restoration_required():
        return (state/'domain.json').exists() and load(state/'domain.json').get('restoration_required')
    def restore_if_needed(after_check=False):
        if not restoration_required():return
        for attempt in range(1,RESTORE_TRIES+1):
            if after_check or attempt>1:wait_for_camera(state)
            guide.status('Setting the camera back to Eufy\'s update server…')
            get_ready()
            try:stage('restore-domain','--execute')
            except Stop:
                if attempt==RESTORE_TRIES:raise
                continue
            if not restoration_required():return
        require(not restoration_required(),
                'Restoration remains unresolved. Resume this same session before doing anything else.')
    def fresh_login():
        if session(state).get('dsk_expiration',0)<time.time()+180:
            guide.status('Signing in again; the camera connection key is about to expire…')
            extra=['--model',target['station_sn'][:6]]
            if args.show_password:extra+=['--show-password']
            stage('login',*extra,*login_options)
    if (state/'install-attempt.json').exists() and phase=='firmware_dispatch_pending':
        # A transfer that broke before the image arrived installed nothing; any other outcome goes to verify.
        from workflow import ssh_port_state
        if ssh_port_state(load(state/'network.json')['camera_ip'])=='refused':
            guide.section(5,'An install was started earlier; checking whether the firmware reached the camera.')
            # Not eligible is not a failure: the attempt is kept and goes on to verification below.
            try:stage('set-aside-attempt','--execute')
            except Stop:
                # Checking it needs the installer's SSH. While the camera still refuses that, say so here
                # instead of failing a second time on the same closed port.
                require(ssh_port_state(load(state/'network.json')['camera_ip'])!='refused',
                        'The earlier attempt is kept, for the reason above. This check sent no firmware and changed nothing on the camera.')
                guide.note('The earlier attempt is kept; checking it instead.')
    if not (state/'install-attempt.json').exists():
        restore_if_needed()
        if not (state/'network.json').exists():
            suggested=target.get('cloud_ip','')
            try:camera=ipv4(getattr(args,'camera_ip',None) or suggested)
            except Stop:camera=ipv4(input(guide.PAD+'Camera LAN IP (not available from account): ').strip())
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
                s.connect((camera,32108));host=s.getsockname()[0] # Routing lookup only; sends no payload.
            host=ipv4(getattr(args,'host_ip',None) or host)
            guide.detail('Camera at '+camera+', this '+COMPUTER+' at '+host+'.')
            stage('configure','--camera-ip',camera,'--host-ip',host)
        guide.section(3,'A few minutes. Nothing is sent to the camera.')
        from build_sources import current
        if (not (state/'build.json').exists() or
                load(state/'build.json').get('recovery_version')!=1 or
                not current(load(state/'build.json'))):
            guide.status('Downloading and checking Eufy\'s firmware and the build tools…')
            stage('prepare')
            guide.status('Building…')
            stage('build')
        guide.done('Firmware built for this camera.')
        from installation_status import describe
        require(describe(state)['candidate']['recovery_checks_pass'],
                'Candidate integrity or target binding failed. Rebuild for this session before any Bluetooth change.')
        network=load(state/'network.json')
        if not network.get('ble_uuid') and network.get('ble_name_source')!='cloud_bt_mac':
            stage('discover')
        from workflow import binding
        guide.section(4,'It asks this '+COMPUTER+' for an update. Nothing is installed.')
        probe=load(state/'probe.json') if (state/'probe.json').exists() else {}
        probe_fresh=(probe.get('binding')==binding(state) and probe.get('time',0)>time.time()-3600 and
                     probe.get('firmware_served') is False)
        if not probe_fresh:
            fresh_login()
            get_ready()
            try:stage('probe','--execute')
            except Stop:
                if not restoration_required():raise
            restore_if_needed(after_check=True)
            probe=load(state/'probe.json') if (state/'probe.json').exists() else {}
            require(probe.get('binding')==binding(state) and probe.get('firmware_served') is False,
                    stage_failure(args,state,'The update check'))
        guide.done('The camera can update from this '+COMPUTER+'.')
        domain=load(state/'domain.json')
        require(not domain.get('restoration_required') and
                (domain.get('restoration_acknowledged') is True or domain.get('persistence_verified') is True),
                'Server restoration has not been acknowledged. Restore the original address before proceeding.')
        build=load(state/'build.json')
        guide.section(5)
        confirmation(label,target,build,getattr(args,'name',None))
        if preflight_only:
            guide.done('Checks complete; nothing installed. To install, run this again without --preflight-only:')
            guide.note(resume_command(args,state))
            return
        from prompts import confirm_camera
        require(confirm_camera('Install firmware on',target,getattr(args,'name',None)),'Stopped before firmware dispatch.')
        fresh_login()
        get_ready()
        stage('install','--execute')
    else:
        guide.section(5,'An install was already started; checking how it ended. Nothing is sent again.')
        # Read back the outcome instead of replaying a possibly completed flash.
        stage('verify')
    guide.done('Installed and read back.')
    complete_streaming(args,state,stage)
