"""Private registry of selected-camera installations; no network operations."""
import hashlib
from pathlib import Path
from common import load,save,session,private_dir,require,lock,camera_label,Stop
from control import directory

def records(root):
    folder=directory(directory(root)/'installations')
    rows=[]
    for path in sorted(folder.glob('*.json')):
        entry=load(path)
        require(entry.get('schema')==1,'Unrecognized installation registry entry.')
        try:state=private_dir(Path(entry['state']))
        except FileNotFoundError:raise Stop('A tracked installation directory is missing. Restore it before resuming or starting another installation for that camera.') from None
        target=session(state)
        digest=hashlib.sha256(target['station_sn'].encode()).hexdigest()
        require(entry.get('identity_sha256')==digest and path.stem==digest,'Installation registry identity mismatch.')
        rows.append((entry,state,target,load(state/'state.json').get('phase')))
    return rows

def register(root,state,target,options=None):
    root=directory(root);state=private_dir(state)
    digest=hashlib.sha256(target['station_sn'].encode()).hexdigest()
    require(session(state)['station_sn']==target['station_sn'],'Selected camera differs from the installation session.')
    with lock(root):
        folder=directory(root/'installations');path=folder/(digest+'.json')
        if path.exists():
            previous=load(path)
            require(previous.get('schema')==1 and previous.get('identity_sha256')==digest,'Installation registry identity mismatch.')
            try:old=private_dir(Path(previous['state']))
            except FileNotFoundError:raise Stop('The previous installation directory is missing. Restore it before replacing this camera installation record.') from None
            require(hashlib.sha256(session(old)['station_sn'].encode()).hexdigest()==digest,'Previous installation identity changed.')
            if old!=state:
                domain=load(old/'domain.json') if (old/'domain.json').exists() else {}
                require(not domain.get('restoration_required'),'The previous installation still needs server-address restoration. Use install --resume.')
                phase=load(old/'state.json').get('phase')
                require(phase=='confirmed','This camera has an unfinished installation. Use install --resume instead of starting another session.')
        saved_options={}
        if options is not None:
            for name in ('name','account','remember','validate'):
                value=getattr(options,name,None)
                if value is not None:saved_options[name]=value
        save(path,{'schema':1,'identity_sha256':digest,'state':str(state),'options':saved_options})

def enrolled(root,state,target):
    """Check the local handoff, without connecting or treating firmware as undone."""
    digest=hashlib.sha256(target['station_sn'].encode()).hexdigest()
    for path in root.glob('*.json'):
        record=load(path)
        if (record.get('schema')==1 and record.get('identity_sha256')==digest
                and record.get('key')==str(state/'ssh_key')
                and record.get('known_hosts')==str(state/'known_hosts')):
            return True
    return False

def choose(root,model=None,include_completed=False,options=None):
    root=directory(root)
    with lock(root):
        rows=[r for r in records(root) if (model is None or r[2]['station_sn'][:6]==model)
              and (include_completed or r[3]!='confirmed' or not enrolled(root,r[1],r[2]))]
    require(rows,'No matching unfinished installation is tracked. Use install --state PATH for an older session, or add --validate to resume a completed installation.')
    if len(rows)==1:
        selected=rows[0]
    else:
        print('Choose the installation to resume:')
        for n,(_,_,target,phase) in enumerate(rows,1):
            from installation_status import PHASES
            print(str(n)+'. '+camera_label(target)+' — '+PHASES.get(phase,('Saved checkpoint',''))[0])
        try:answer=input('Camera number (Enter to cancel): ').strip()
        except EOFError:answer=''
        require(answer.isdecimal() and 1<=int(answer)<=len(rows),'Resume cancelled; no camera contacted.')
        selected=rows[int(answer)-1]
    if options is not None:
        saved=selected[0].get('options',{})
        for name in ('name','account'):
            value=saved.get(name)
            require(value is None or isinstance(value,str),'Invalid saved installation preference.')
            if not getattr(options,name,None) and value is not None:setattr(options,name,value)
        for name in ('remember','validate'):
            value=saved.get(name,False)
            require(type(value) is bool,'Invalid saved installation preference.')
            if value:setattr(options,name,True)
    print('Resuming '+camera_label(selected[2])+'.',flush=True)
    return selected[1]
