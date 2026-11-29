"""Saved update checkpoints only. Never connects to or changes a camera."""
import shlex
from pathlib import Path
from common import load,private_dir,require
from control import alias

ATTEMPTS={
    'preparing-trigger':'Dispatch preparation was interrupted. Recovery review is required before another update.',
    'local-executor-starting':'Local update executor startup was requested. Dispatch is not confirmed; keep power connected and inspect recovery records before another update.',
    'watchdog-handoff-requested':'Watchdog handoff was requested. Keep power connected; recovery review is required.',
    'pre-trigger-failed-reboot-requested':'Dispatch failed before the trigger and a reboot was requested. Recovery review is required.',
    'trigger-dispatching':'Update was dispatched or may have been dispatched. Resume verifies it; it never resends firmware.',
    'verified':'The saved update passed firmware and startup verification.',
}

VERIFICATION_STAGES={
    'waiting-reboot':'Waiting to verify a new camera boot.',
    'checking-startup':'Checking streaming startup.',
    'reading-firmware':'Reading back installed firmware.',
    'checking-final-health':'Checking streaming health after firmware readback.',
    'checking-updater-block':'Checking that updater blocking was preserved.',
    'complete':'Verification completed.',
}

def describe(root,camera,state=None):
    root=private_dir(root);camera=alias(camera)
    path=root/(camera+'.json')
    require(path.exists(),'Camera is not enrolled. Use eufyctl list to see saved names.')
    target=load(path)
    require(target.get('schema')==1 and isinstance(target.get('identity_sha256'),str) and len(target['identity_sha256'])==64,
            'Invalid saved camera identity. Inspect enrollment before using update records.')
    command=['./eufyctl']
    if root!=Path.home()/'.config/eufyctl':command+=['--config-dir',str(root)]
    command+=['update',camera]
    result={'camera':camera,'camera_contacted':False,'reachability_checked':False,
            'payload_integrity_checked':False,'recorded':False,'phase':'none'}
    if state is None:
        index=root/'updates'/(camera+'.json')
        if not index.exists():
            return {**result,'resume_command':shlex.join(command),'message':'No update session is recorded for this camera.'}
        entry=load(index)
        require(entry.get('schema')==1 and entry.get('identity_sha256')==target.get('identity_sha256'),
                'Saved update index belongs to a different camera.')
        state=Path(entry['state'])
    else:
        command+=['--state',str(Path(state).absolute())]
    try:state=private_dir(state)
    except FileNotFoundError:
        return {**result,'recorded':True,'phase':'missing-state','message':'The saved update directory is missing. Restore it before attempting another update.','resume_command':None}
    record=load(state/'root-update.json')
    require(record.get('identity_sha256')==target.get('identity_sha256'),'Saved update belongs to a different camera.')
    result.update(recorded=True,state=str(state),resume_command=shlex.join(command))
    attempt=state/'root-update-attempt.json'
    if attempt.exists():
        saved=load(attempt)
        phase=saved.get('phase')
        result['phase']=phase if phase in ATTEMPTS else 'unknown-attempt'
        result['message']=ATTEMPTS.get(phase,'Unrecognized attempt checkpoint. Inspect recovery records; do not start another update.')
        result['last_update_verified']=phase=='verified'
        stage=saved.get('verification_stage')
        if phase=='trigger-dispatching' and stage in VERIFICATION_STAGES and stage!='complete':
            result['verification_stage']=stage
            result['message']+=' Last verification checkpoint: '+VERIFICATION_STAGES[stage]+' Verification is still pending. Resolve the interruption before resuming.'

        if phase not in ('verified','trigger-dispatching'):result['resume_command']=None
    else:
        phase=record.get('phase')
        result['phase']=phase if phase in ('created','prepared') else 'unknown-preparation'
        result['message']=('Payloads were prepared. Resume asks to update, then rechecks them.' if phase=='prepared'
                           else 'Preparation is incomplete. Resume to continue.' if phase=='created'
                           else 'Unrecognized preparation checkpoint. Inspect the saved session.')
        if phase not in ('created','prepared'):result['resume_command']=None
        result['last_update_verified']=False
        pause=state/'recording-pause.json'
        if pause.exists():
            result['recording_may_be_paused']=True
            result['message']+=' SD recording may be paused. Resume the update, or use eufyctl reboot to restore normal recording. This local receipt does not establish the current camera state.'
    return result
