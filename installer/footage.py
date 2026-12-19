"""List and download the recorder's MP4 clips; read-only on the camera."""
import calendar
from datetime import datetime, timedelta
from pathlib import Path
import re
import shlex
import shutil
import subprocess
from common import Stop, require

CARD='/media/mmcblk0p1'
FOLDERS={'events':'Camera00','continuous':'video/continue'}
NAME=re.compile(r'^(Camera00|video/continue)/(\d{14})\.mp4$')
MAX_ROWS=2000
MAX_DOWNLOAD=200
MAX_DAYS=7
EVENT_HOLD_S=7  # events mode writes 7 s behind capture (RW_EVENT_AHEAD_MS)


def parse_time(text,today,end=False):
    """HH:MM[:SS] means today; a bare date is its start, or its end for --until."""
    text=text.strip()
    for fmt in ('%H:%M','%H:%M:%S'):
        try:return datetime.combine(today,datetime.strptime(text,fmt).time())
        except ValueError:pass
    for fmt in ('%Y-%m-%d %H:%M','%Y-%m-%d %H:%M:%S','%Y-%m-%dT%H:%M','%Y-%m-%dT%H:%M:%S'):
        try:return datetime.strptime(text,fmt)
        except ValueError:pass
    try:day=datetime.strptime(text,'%Y-%m-%d')
    except ValueError:raise Stop('Use a time like 14:30, 2026-11-25 or "2026-11-25 14:30".') from None
    return day+timedelta(days=1,seconds=-1) if end else day


def prefixes(since,until):
    """Hour-sized name globs, from the hour before since so overlapping clips show."""
    hour=(since-timedelta(hours=1)).replace(minute=0,second=0)
    out=[]
    while hour<=until:
        out.append(hour.strftime('%Y%m%d%H'));hour+=timedelta(hours=1)
    return out


def command(folders,globs):
    loops=' '.join(shlex.quote(FOLDERS[f]) for f in folders)
    return (f"awk '$2==\"{CARD}\" && $3==\"ext4\" {{m=1}} END {{exit !m}}' /proc/mounts || {{ echo NOCARD; exit 0; }}\n"
            f"cd {CARD} || exit 1\n"
            "date +%s; date +%Y%m%d%H%M%S; awk '{print int($1)}' /proc/uptime\n"
            f"for d in {loops}; do for p in {' '.join(globs)}; do for f in \"$d/$p\"*.mp4; do\n"
            " test -f \"$f\" && stat -c '%s %Y %n' \"$f\"\n"
            f"done; done; done | sed -n '1,{MAX_ROWS+1}p'\n")


def parse(text,since,until):
    lines=text.splitlines()
    require(lines and lines[0]!='NOCARD','The SD card is not mounted on this camera.')
    require(len(lines)>=3 and lines[0].isdigit() and re.fullmatch(r'\d{14}',lines[1]) and lines[2].isdigit(),
            'Unexpected camera reply.')
    now=int(lines[0]);local_now=datetime.strptime(lines[1],'%Y%m%d%H%M%S')
    offset=calendar.timegm(local_now.timetuple())-now
    boot=now-int(lines[2])
    rows=lines[3:]
    require(len(rows)<=MAX_ROWS,f'More than {MAX_ROWS} clips in that range. Choose a shorter range.')
    clips=[]
    for row in rows:
        size,mtime,path=row.split(' ',2)
        match=NAME.match(path)
        if not match or not size.isdigit() or not mtime.isdigit():continue
        start=datetime.strptime(match.group(2),'%Y%m%d%H%M%S')
        events=match.group(1)=='Camera00'
        began=calendar.timegm(start.timetuple())-offset
        # A clip open at a restart is finished after the next boot, so its time stamp says nothing about its length.
        cut=began<boot<int(mtime)
        length=(boot-began if cut else int(mtime)-began-(EVENT_HOLD_S if events else 0))
        end=start+timedelta(seconds=max(length,0))
        if start>until or end<since:continue
        clips.append({'name':match.group(2)+'.mp4','folder':'events' if events else 'continuous',
                      'path':path,'start':start.isoformat(sep=' '),'length_s':length if 0<=length<=3600 and not cut else None,
                      'size':int(size),'recording':not cut and now-int(mtime)<(EVENT_HOLD_S if events else 0)+5,
                      'cut_by_restart':cut})
    clips.sort(key=lambda c:(c['start'],c['folder']))
    return {'camera_time':local_now.isoformat(sep=' '),'since':since.isoformat(sep=' '),
            'until':until.isoformat(sep=' '),'clips':clips}


def today(target,ssh):
    stamp=ssh(target,'date +%Y%m%d%H%M%S').strip()
    require(re.fullmatch(r'\d{14}',stamp),'Unexpected camera clock reply.')
    return datetime.strptime(stamp,'%Y%m%d%H%M%S')


def listing(target,ssh,*,folder=None,since=None,until=None,names=()):
    now=today(target,ssh)
    if names:
        stamps=sorted(re.sub(r'\.mp4$','',n) for n in names)
        for s in stamps:require(re.fullmatch(r'\d{14}',s),'Clip names look like 20261125143000.mp4.')
        first=datetime.strptime(stamps[0],'%Y%m%d%H%M%S');last=datetime.strptime(stamps[-1],'%Y%m%d%H%M%S')
        start,stop=first,last
    else:
        start=parse_time(since,now.date()) if since else now.replace(hour=0,minute=0,second=0)
        stop=parse_time(until,now.date(),end=True) if until else now
    require(start<=stop,'--since is after --until.')
    require(stop-start<=timedelta(days=MAX_DAYS),f'Choose a range of {MAX_DAYS} days or less.')
    folders=[folder] if folder else ['events','continuous']
    result=parse(ssh(target,command(folders,prefixes(start,stop)),timeout=60),start,stop)
    if names:
        wanted={s+'.mp4' for s in stamps}
        result['clips']=[c for c in result['clips'] if c['name'] in wanted]
        missing=sorted(wanted-{c['name'] for c in result['clips']})
        require(not missing,'Not on the card: '+', '.join(missing))
    return result


def probe(path):
    ffprobe=shutil.which('ffprobe')
    require(ffprobe,'ffprobe is needed to check downloads. Install FFmpeg first.')
    out=subprocess.run([ffprobe,'-v','error','-show_entries','format=duration','-of','csv=p=0',str(path)],
                       capture_output=True,text=True,timeout=60)
    try:return float(out.stdout.strip()) if out.returncode==0 else None
    except ValueError:return None


def download(target,ssh,camera,output,**selection):
    found=listing(target,ssh,**selection)
    clips=[c for c in found['clips'] if not c['recording']]
    skipped=[c['name'] for c in found['clips'] if c['recording']]
    require(len(clips)<=MAX_DOWNLOAD,f'{len(clips)} clips selected; download at most {MAX_DOWNLOAD} at a time.')
    from host import shown_path
    root=Path(output).expanduser()/camera
    results=[]
    for clip in clips:
        folder=root/clip['folder'];folder.mkdir(parents=True,exist_ok=True)
        final=folder/clip['name']
        if final.exists() and final.stat().st_size==clip['size']:
            results.append({**clip,'local':shown_path(final),'status':'already downloaded'});continue
        part=final.with_suffix('.mp4.part')
        data=ssh(target,'cat '+shlex.quote(CARD+'/'+clip['path']),binary=True,timeout=30+clip['size']//200000)
        if len(data)!=clip['size']:
            results.append({**clip,'status':'size changed on the camera; not saved'});continue
        part.write_bytes(data)
        duration=probe(part)
        if not duration:
            part.unlink();results.append({**clip,'status':'not a readable MP4; not saved'});continue
        part.rename(final)
        results.append({**clip,'local':shown_path(final),'status':'saved','duration_s':round(duration,1)})
    return {'camera':camera,'output':shown_path(root),'clips':results,'still_recording':skipped,
            'camera_changes':False}
