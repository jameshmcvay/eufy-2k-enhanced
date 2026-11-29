"""Reclaim verified, obsolete SD update payloads; never recordings or host copies."""
import hashlib,json,math,os,re,shlex,stat
from pathlib import Path
from common import Stop,require,load,save,private_dir,lock
import control

SD='/media/mmcblk0p1'
STAGE=re.compile(r'/media/mmcblk0p1/\.eufy-update-[0-9a-f]{16}')
KEEP=5
LIMIT=40
CHECKS=('target_verified','appfs_readback_verified','kernel_readback_verified','manifest_verified')

def candidate(state,identity):
    """All four independent records must agree on camera and completed image."""
    state=private_dir(state)
    r=load(state/'root-update.json');a=load(state/'root-update-attempt.json')
    b=load(state/'build.json');v=load(state/'verification.json')
    require(r.get('identity_sha256')==b.get('target_id_sha256')==v.get('target_id_sha256')==identity,'Update ownership differs.')
    require(a.get('phase')=='verified' and all(v.get(k) is True for k in CHECKS),'Update readbacks are incomplete.')
    digest=b.get('sha256')
    require(isinstance(digest,str) and re.fullmatch('[0-9a-f]{64}',digest) and digest==a.get('image_sha256')==r.get('image_sha256')==v.get('image_sha256'),'Update image records disagree.')
    directory=r.get('stage_dir');require(isinstance(directory,str) and STAGE.fullmatch(directory),'Unrecognized update directory.')
    require(type(v.get('time')) in (int,float) and math.isfinite(v['time']) and v['time']>0,'Invalid verification time.')
    payloads=r.get('payloads');require(isinstance(payloads,dict) and set(payloads)=={'appfs.img','uImage'},'Unexpected update payloads.')
    for name in payloads:
        e=payloads[name];require(isinstance(e,dict) and type(e.get('bytes')) is int and 0<e['bytes']<=16*1024**2,'Invalid payload size.')
        for key,size in (('md5',32),('sha256',64)):
            require(isinstance(e.get(key),str) and re.fullmatch('[0-9a-f]{'+str(size)+'}',e[key]),'Invalid payload digest.')
    require(payloads['appfs.img']['sha256']==digest and payloads['uImage']['sha256']==b.get('kernel_sha256'),'Payload/build hashes disagree.')
    return {'state':str(state),'directory':directory,'time':v['time'],'payloads':payloads,'local':{'appfs.img':b['image'],'uImage':b['kernel']}}

def local_copies(row):
    for name,path in row['local'].items():
        fd=os.open(path,os.O_RDONLY|os.O_NOFOLLOW)
        with os.fdopen(fd,'rb') as f:
            st=os.fstat(f.fileno());e=row['payloads'][name]
            require(stat.S_ISREG(st.st_mode) and st.st_uid==os.getuid() and st.st_size==e['bytes'],'Retained local recovery copy is missing or changed.')
            data=f.read(e['bytes']+1)
        require(len(data)==e['bytes'] and hashlib.sha256(data).hexdigest()==e['sha256'] and hashlib.md5(data).hexdigest()==e['md5'],'Retained local recovery copy differs.')

def search_directory(path):
    # A session parent contains names, not credentials. Each selected child is
    # still validated by private_dir (0700). Refuse writable/shared ownership
    # of the parent so another user cannot replace those children while scanning.
    path=Path(path).expanduser().absolute();st=path.lstat()
    require(stat.S_ISDIR(st.st_mode) and st.st_uid==os.getuid() and not st.st_mode&0o022,
            'Update search directory must be owned by you, not writable by others, and not a symlink.')
    return path

def roots(config,camera,extra=()):
    paths=[Path.home()/'.local/state/eufy-installer',*extra]
    index=config/'updates'/(control.alias(camera)+'.json')
    if index.exists():paths.append(Path(load(index)['state']).parent)
    return sorted({search_directory(p) for p in paths if Path(p).exists() or Path(p).is_symlink()},key=str)

def plan(target,search,ssh):
    raw=ssh(target,'for d in '+SD+'/.eufy-update-*; do if test -d "$d" && test ! -L "$d"; then printf "%s\\n" "$d"; fi; done')
    present={line for line in raw.splitlines() if STAGE.fullmatch(line)}
    rows=[];seen=set()
    for base in search:
        for f in sorted(search_directory(base).glob('*/root-update.json')):
            try:row=candidate(f.parent,target['identity_sha256'])
            except (Stop,OSError,ValueError,KeyError,TypeError):continue
            if row['directory'] not in present:continue
            require(row['directory'] not in seen,'Ambiguous ownership of an update directory; cleanup stopped.')
            seen.add(row['directory']);rows.append(row)
    rows.sort(key=lambda r:(r['time'],r['directory']))
    chosen=rows[:-KEEP][:LIMIT]
    for row in chosen:local_copies(row)
    return {'schema':1,'identity_sha256':target['identity_sha256'],'phase':'planned','selected':chosen,
            'preserved_recent':[r['directory'] for r in rows[-KEEP:]],'completed':[],
            'recordings_modified':False,'local_recovery_copies_removed':False}

def guard(boot):
    require(isinstance(boot,str) and re.fullmatch('[0-9a-f-]{36}',boot),'Camera boot identity is invalid.')
    return '''set -eu
 test "$(cat /proc/sys/kernel/random/boot_id)" = '''+shlex.quote(boot)+'''
 test "$(cat /tmp/eufy-streaming/status)" = confirmed
 test "$(md5sum /userdata/user_info/ota_label | awk '{print $1}')" = f1d3ff8443297732862df21dc4e57262
 test -d /media/mmcblk0p1 && test ! -L /media/mmcblk0p1 || exit 1
 awk '$2=="/media/mmcblk0p1" {found=1} END {exit !found}' /proc/mounts
'''

def remove_command(row,boot):
    d=row['directory'];require(STAGE.fullmatch(d),'Unsafe cleanup path.')
    q=shlex.quote(d)
    cmd=guard(boot)+'d='+q+'''
 test ! -L "$d"
 if test ! -e "$d"; then echo 'absent 0'; exit 0; fi
 test -d "$d"
 # Enumerate hidden entries too; never remove an unexpected file or directory.
 for f in "$d"/* "$d"/.[!.]* "$d"/..?*; do
   if test -e "$f" || test -L "$f"; then
     case "$f" in "$d/appfs.img"|"$d/uImage") ;; *) exit 1;; esac
   fi
 done
 bytes=0
'''
    # Validate every remaining file before deleting any of them. Missing files
    # permit reconciliation after a lost acknowledgement, never a flash replay.
    for name,e in row['payloads'].items():
        qf=shlex.quote(d+'/'+name)
        cmd+='f='+qf+'''
 test ! -L "$f"
 if test -e "$f"; then
   test -f "$f"
   test "$(/bin/busybox stat -c %s "$f")" = '''+str(e['bytes'])+'''
   test "$(md5sum "$f" | awk '{print $1}')" = '''+e['md5']+'''
 fi
'''
    for name,e in row['payloads'].items():
        cmd+='f='+shlex.quote(d+'/'+name)+f'; if test -e "$f"; then rm "$f"; bytes=$((bytes+{e["bytes"]})); fi\n'
    return cmd+''' rmdir "$d"
 sync
 printf 'removed %s\\n' "$bytes"
'''

def perform(target,config,camera,*,search=None,dry_run=False,ssh=None):
    """Caller holds the configuration lock. Pending deletion is revalidated."""
    ssh=ssh or control.ssh
    folder=config/'cleanup'
    if not dry_run:folder.mkdir(mode=0o700,exist_ok=True)
    if folder.exists():private_dir(folder)
    journal=folder/(control.alias(camera)+'.json')
    old=load(journal) if journal.exists() else None
    if old:
        require(old.get('schema')==1 and old.get('phase') in ('planned','applying','uncertain','complete'),'Unrecognized cleanup journal; inspect before continuing.')
    if old and old.get('phase') in ('applying','uncertain'):
        require(old.get('schema')==1 and old.get('identity_sha256')==target['identity_sha256'],'Pending cleanup belongs to another camera.')
        job=old
    else:job=plan(target,search if search is not None else roots(config,camera),ssh)
    require(job['identity_sha256']==target['identity_sha256'],'Cleanup camera changed.')
    require(isinstance(job.get('selected'),list) and isinstance(job.get('completed'),list) and len(job['completed'])<=len(job['selected'])<=LIMIT,'Invalid cleanup progress.')
    require([r.get('directory') for r in job['completed']]==[r.get('directory') for r in job['selected'][:len(job['completed'])]],'Cleanup progress does not match its plan.')
    if dry_run:return {'dry_run':True,'eligible_directories':len(job['selected'])-len(job['completed']),
                       'recent_verified_directories_preserved':len(job['preserved_recent']),'recordings_modified':False}
    if not job['selected']:return {'dry_run':False,'completed_directories':0,'confirmed_removed_bytes':0,'recordings_modified':False}
    boot=ssh(target,'cat /proc/sys/kernel/random/boot_id').strip();guard(boot)
    job.update(phase='applying',boot=boot);save(journal,job)
    try:
        for row in job['selected'][len(job['completed']):]:
            current=candidate(Path(row['state']),target['identity_sha256'])
            require(current==row,'Cleanup evidence changed; no further files removed.')
            local_copies(current)
            job['pending_directory']=row['directory'];save(journal,job)
            reply=ssh(target,remove_command(current,boot),timeout=90).strip()
            match=re.fullmatch(r'(removed|absent) ([0-9]+)',reply)
            require(match and int(match[2])<=sum(e['bytes'] for e in row['payloads'].values()),'Cleanup acknowledgement is missing or invalid; resume cleanup to reconcile it.')
            job['completed'].append({'directory':row['directory'],'confirmed_removed_bytes':int(match[2])})
            job.pop('pending_directory',None);save(journal,job)
        job['phase']='complete';save(journal,job)
    except BaseException:
        job['phase']='uncertain';save(journal,job);raise
    return {'dry_run':False,'completed_directories':len(job['completed']),
            'confirmed_removed_bytes':sum(r['confirmed_removed_bytes'] for r in job['completed']),
            'recent_verified_directories_preserved':len(job['preserved_recent']),
            'recordings_modified':False,'local_recovery_copies_removed':False}

def after_update(target,config,camera):
    # The firmware verification journal is already terminal. A maintenance
    # failure must not turn a successful update into an ambiguous flash attempt.
    try:
        result=perform(target,config,camera)
        if result['completed_directories']:print('Removed obsolete installer payloads; recordings and local recovery copies retained.',flush=True)
    except (Stop,OSError,ValueError,KeyError,TypeError,KeyboardInterrupt):
        print('Update remains verified. Old installer payload cleanup is pending; run eufyctl cleanup '+control.alias(camera)+' to retry.',flush=True)

def run(args):
    config=control.directory(args.config_dir)
    with lock(config):
        target=control.target_load(config,args.camera)
        result=perform(target,config,args.camera,search=roots(config,args.camera,args.state_root),dry_run=args.dry_run)
        if args.json:print(json.dumps(result,indent=2))
        elif args.dry_run:print(str(result['eligible_directories'])+' obsolete verified update folders eligible; recordings and local recovery copies will be retained.')
        else:print('Cleanup complete: '+str(result['completed_directories'])+' old update folders cleared. Recordings and local recovery copies retained.')
