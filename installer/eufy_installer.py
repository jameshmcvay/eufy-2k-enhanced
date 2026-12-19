#!/usr/bin/env python3
"""Owner-operated native streaming installer. Runs on macOS, Apple Silicon or Intel, and on Windows through MSYS2."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import host
from common import HERE, Stop, require, private_dir, new_state, load, session, lock

def doctor(verbose=True):
    checks={name: bool(shutil.which(name)) for name in host.required_tools()}
    checks['supported_computer'] = host.supported()
    checks['private_file_modes'] = not host.WINDOWS or host.private_modes_work(Path.home())
    checks['python_3_12_or_newer'] = sys.version_info >= (3,12)
    if verbose:
        print(json.dumps(checks,indent=2))
        # Only installing a camera needs it, so this alone is no failure here.
        if all(checks.values()) and host.bluetooth_problem():print(host.bluetooth_problem())
    else:
        from guide import active
        if not active() or not all(checks.values()):
            print('Requirements ready.' if all(checks.values()) else 'Missing requirements: '+', '.join(k for k,v in checks.items() if not v))
    require(all(checks.values()), 'Prerequisites are missing. '+('Run windows\\setup.cmd again; it installs them. ' if host.WINDOWS else 'Install Node >=20, Python >=3.12, Xcode command-line tools, squashfs and FFmpeg. ')+host.requirement())

def main():
    os.umask(0o077)
    from guide import indent_stage_output
    indent_stage_output()
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('command', choices=['wizard','doctor','new','login','status','prepare','build','scan','discover','configure','probe','install','verify','set-aside-attempt','rtsp','trial','confirm','rollback','restore-domain'])
    source=p.add_mutually_exclusive_group()
    source.add_argument('--state',type=Path)
    source.add_argument('--resume',action='store_true',help='Wizard: choose a tracked installation')
    p.add_argument('--name',help='Wizard: local camera name after confirmed installation')
    p.add_argument('--model',choices=['T8400P','T8410P'])
    p.add_argument('--show-password',action='store_true')
    p.add_argument('--remember',action='store_true')
    p.add_argument('--account')
    p.add_argument('--preflight-only',action='store_true',help='Wizard: stop after a restored no-firmware probe, before flashing')
    p.add_argument('--camera-ip');p.add_argument('--host-ip');p.add_argument('--ble-uuid');p.add_argument('--ble-name')
    p.add_argument('--port',type=int,default=8080)
    p.add_argument('--execute',action='store_true',help='Allow the selected camera-changing stage after its preflight.')
    p.add_argument('--camera-is-stock',action='store_true',help='set-aside-attempt: close an attempt made before v1.6 on your statement that the camera runs stock firmware')
    p.add_argument('--camera-mac',help='set-aside-attempt: the camera\'s MAC address from the Eufy app\'s About Device page, when the account\'s record differs')
    p.add_argument('--validate',action='store_true',help='Wizard: include extended playback validation')
    confirmation=p.add_mutually_exclusive_group()
    confirmation.add_argument('--automated',action='store_true',help='Use automated streaming checks without claiming Home playback verification')
    confirmation.add_argument('--playback-confirmed',action='store_true',help='Owner has tested live video/audio and a fresh HSV clip.')
    a=p.parse_args()
    require(a.camera_mac is None or a.command=='set-aside-attempt','--camera-mac applies only to set-aside-attempt.')
    if a.command=='wizard':
        from wizard import wizard
        wizard(a);return
    if a.command=='doctor':doctor();return
    if a.command=='new':print(new_state());return
    require(a.state is not None, '--state is required.')
    state=private_dir(a.state)
    with lock(state):
        if a.command=='login':
            args=['node',HERE/'cloud.js','--state',state]
            if a.model:args+=['--model',a.model]
            if a.show_password:args+=['--show-password']
            if a.remember:args+=['--remember']
            account=a.account or (session(state).get('credential_account') if (state/'session.json').exists() else None) or 'default'
            args+=['--account',account]
            if (state/'session.json').exists():args+=['--refresh']
            finished=subprocess.run([str(x) for x in args],env=host.node_environment()).returncode==0
            if host.WINDOWS:
                # Node.js cannot set permissions there.
                for path in state.glob('*.json'):
                    if not path.is_symlink():path.chmod(0o600)
            require(finished,'Login did not finish; no camera commands sent.')
        elif a.command=='status':
            from installation_status import describe
            print(json.dumps(describe(state),indent=2))
        elif a.command in ('prepare','build'):
            from build import prepare, build
            if a.command=='prepare':prepare(state)
            else:build(state)
        else:
            from workflow import dispatch
            dispatch(a,state)

if __name__=='__main__':
    host.localize()
    try:main()
    except KeyboardInterrupt:print('\nInterrupted. Resume from status; do not disconnect camera power during an update.',file=sys.stderr);sys.exit(130)
    except Stop as e:
        from guide import active,PAD
        print((PAD+'✗ ' if active() else '')+str(e),file=sys.stderr);sys.exit(1)
    except Exception as e:
        print(f'Stopped: {type(e).__name__}. Raw diagnostics withheld to protect credentials.',file=sys.stderr);sys.exit(1)
