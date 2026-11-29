"""Build the private audio capture-time candidate; never deploy it."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
HERE=Path(__file__).resolve().parent
sys.path.insert(0,str(HERE.parent/'research'))
from audio_rate_audit import checked,APP_SHA,DRIVER_SHA,mapped,section
from audio_dma_getter_audit import GETTER_SHA256,GETTER_BYTES
from audio_driver_policy import patch
from build_capture_time_module import elf_symbols
from streaming_profile import profile

REGIONS=((0x85c500,0x85c508),(0x85c660,0x85c6c4),(0x832950,0x83296c),(0x82e404,0x82e504))
EXPORTS=('eufy_capture_cursor_read','eufy_capture_cursor_stamp',
         'eufy_capture_cursor_read_bridge','eufy_capture_cursor_stamp_bridge',
         'eufy_capture_cursor_install','eufy_capture_cursor_lookup',
         'eufy_capture_cursor_stats','eufy_capture_cursor_tags')
IMPORTS={'open','close','pread64','mmap64','munmap','fopen','fgets','fclose',
         'getenv','sscanf','strcmp','readlink','mprotect','cacheflush','memcpy'}

def build(vendor,driver,destination,zig,event_log=False,cpu_log=False,capture_nice=False):
 if cpu_log and not event_log:raise ValueError('CPU context requires the first-fault event log')
 app=checked(vendor,APP_SHA);original=checked(driver,DRIVER_SHA)
 getter=GETTER_BYTES
 if len(getter)!=184 or hashlib.sha256(getter).hexdigest()!=GETTER_SHA256:
  raise ValueError('Unreviewed kernel DMA getter')
 for quality in ('balanced','detail'):
  for fps in (20,25):
   _,candidate=profile(app,quality,fps)
   for start,end in REGIONS:
    if mapped(candidate,start,end-start)!=mapped(app,start,end-start):
     raise ValueError('Audio guard overlaps streaming profile')
 destination=Path(destination);destination.mkdir(parents=True,exist_ok=True)
 lines=['/* Generated from pinned native application, corrected driver and getter. */']
 for i,(start,end) in enumerate(REGIONS):
  words=struct.unpack('<'+'I'*((end-start)//4),mapped(app,start,end-start))
  lines.append('static const uint32_t ac_guard_%d[]={%s};'%(i,','.join(hex(x) for x in words)))
 lines+=['static const struct capture_guard ac_guards[]={']
 lines+=['{0x%x,%d,ac_guard_%d},'%(start,(end-start)//4,i) for i,(start,end) in enumerate(REGIONS)]
 lines+=['};','#define AC_GUARD_COUNT %d'%len(REGIONS)]
 corrected=section(patch(original),'.text');start,end=0x89a0,0x89c8
 words=struct.unpack('<'+'I'*((end-start)//4),corrected[start:end])
 lines+=['#define AC_DRIVER_OFFSET 0x%x'%start,'#define AC_DRIVER_WORDS %d'%len(words),
         'static const uint32_t ac_driver_words[]={%s};'%','.join(hex(x) for x in words),
         'static const uint32_t ac_getter_words[]={%s};'%','.join(hex(x) for x in struct.unpack('<46I',getter))]
 (destination/'audio_capture_cursor_guards.h').write_text('\n'.join(lines)+'\n')
 expected_exports=EXPORTS+(('eufy_capture_cursor_event',) if event_log else ())
 if cpu_log:expected_exports+=('eufy_capture_cursor_cpu',)
 if capture_nice:expected_exports+=('eufy_capture_cursor_priority',)
 export=destination/'exports.map';export.write_text('{ global: '+'; '.join(expected_exports)+'; local: *; };\n')
 sources=[HERE/'audio_capture_cursor_module.c',HERE/'audio_capture_cursor_bridges.S']
 tracked=[*sources,HERE/'audio_capture_sampler.h',HERE/'audio_capture_tags.h',HERE/'audio_capture_status.h',
          HERE.parent/'research/audio_capture_cursor.h',HERE/'capture_time_loader.h',
          Path(__file__),HERE/'audio_driver_policy.py',
          HERE.parent/'research/audio_dma_getter_audit.py',HERE.parent/'research/audio_rate_audit.py',
          HERE/'build_capture_time_module.py',HERE/'streaming_profile.py']
 if event_log:tracked.append(HERE/'audio_capture_event.h')
 if cpu_log:tracked.append(HERE/'audio_capture_cpu.h')
 if capture_nice:tracked.append(HERE/'audio_capture_priority.h')
 hashes={str(p.relative_to(HERE.parent)):hashlib.sha256(p.read_bytes()).hexdigest() for p in tracked}
 options=['-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float',
          '-G0','-fno-builtin','-shared','-fPIC','-nostdlib','-fno-stack-protector',
          '-Oz','-flto','-s','-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections',
          '-Wl,--build-id=none,-Bsymbolic,-z,now,--gc-sections,--version-script='+str(export)]
 if event_log:options.append('-DEUFY_CAPTURE_EVENT_LOG=1')
 if cpu_log:options.append('-DEUFY_CAPTURE_CPU_LOG=1')
 if capture_nice:options.append('-DEUFY_CAPTURE_NICE=1')
 paths=[destination/'audio-capture-cursor.so',destination/'audio-capture-cursor-repeat.so']
 for output in paths:
  subprocess.run([str(zig),'cc',*options,'-I',str(destination),*map(str,sources),'-o',str(output)],check=True)
 blob=paths[0].read_bytes()
 if blob!=paths[1].read_bytes():raise ValueError('Nonreproducible module')
 imports,exports=elf_symbols(blob)
 allowed_imports=IMPORTS|({'clock_gettime','getrusage'} if cpu_log else set())
 if capture_nice:allowed_imports|={'sched_getscheduler','getpriority','setpriority'}
 if imports-allowed_imports or set(exports)!=set(expected_exports):raise ValueError('Unexpected ABI: '+repr((imports,set(exports))))
 phoff=struct.unpack_from('<I',blob,28)[0];size,count=struct.unpack_from('<HH',blob,42)
 for i in range(count):
  p=struct.unpack_from('<8I',blob,phoff+i*size)
  if p[0]==1 and (p[4]>p[5] or p[1]+p[4]>len(blob) or p[6]&3==3):raise ValueError('Invalid module mapping')
  if p[0]==2:
   tags=dict(struct.unpack_from('<II',blob,at) for at in range(p[1],p[1]+p[4],8))
   if any(tags.get(k,0) for k in (12,13,25,26,27,28)):raise ValueError('Unexpected automatic initializer/finalizer')
 for p in tracked:
  if hashlib.sha256(p.read_bytes()).hexdigest()!=hashes[str(p.relative_to(HERE.parent))]:raise ValueError('Source changed during build')
 report={'module_sha256':hashlib.sha256(blob).hexdigest(),'bytes':len(blob),'reproducible':True,
         'vendor_sha256':APP_SHA,'original_driver_sha256':DRIVER_SHA,'getter_sha256':GETTER_SHA256,
         'sources':hashes,'exports':exports,'imports':sorted(imports),
         'optimization':'-Oz -flto; native ABI and real loader checks required for the resulting digest',
         'installed':False,'camera_contacted':False,
         'event_log':bool(event_log),'event_log_bytes':7200 if event_log else 0,
         'cpu_log':bool(cpu_log),'cpu_log_bytes':5648 if cpu_log else 0,
         'capture_nice':bool(capture_nice),'capture_nice_value':-5 if capture_nice else None,
         'scope':'Private candidate. Sampler/module fault tests, native libc ABI audit and live qualification required. Optional capture-only ordinary nice policy; no PCM/timestamp edits or launcher admission.'}
 (destination/'build-report.json').write_text(json.dumps(report,indent=2)+'\n');return report

if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('vendor',type=Path)
 p.add_argument('driver',type=Path);p.add_argument('destination',type=Path)
 p.add_argument('--zig',type=Path,default=HERE/'work/zig-aarch64-macos-0.14.1/zig')
 p.add_argument('--event-log',action='store_true',help='Retain bounded raw read metadata on the first cursor fault; diagnostic only')
 p.add_argument('--cpu-log',action='store_true',help='Pair the event log with thread CPU time and context-switch counts; diagnostic only')
 p.add_argument('--capture-nice',action='store_true',help='Guarded ordinary nice -5 for the eligible 48kHz capture producer; private candidate only')
 a=p.parse_args();print(json.dumps(build(a.vendor,a.driver,a.destination,a.zig,a.event_log,a.cpu_log,a.capture_nice),indent=2))
