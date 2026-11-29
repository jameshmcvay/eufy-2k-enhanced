"""Build an offline-only sender prototype; no profile/installer integration."""
import argparse,hashlib,json,subprocess,struct
from audio_rate_audit import checked,mapped,APP_SHA
from pathlib import Path
HERE=Path(__file__).resolve().parent

def build(compiler,output,app=None,unlocked_readiness=False):
 output=Path(output);output.mkdir(parents=True,exist_ok=True)
 exports=output/'owned.exports'
 names=['home_sender_owned_entry','home_sender_owned_stats']
 if app:names+=['home_sender_owned_init','home_sender_owned_installed']
 exports.write_text('{ global: '+'; '.join(names)+'; local: *; };\n')
 metadata=output/'metadata-discard.ld'
 metadata.write_text('SECTIONS { /DISCARD/ : { *(.pdr) *(.comment) *(.mdebug.abi32) } } INSERT AFTER .bss;\n')
 sources=[HERE/'home_sender_owned.c',HERE/'home_sender_owned.S']
 if app:
  native=checked(app,APP_SHA)
  regions=((0x48bd0c,0x48d970),(0x48deac,0x48e224),(0x48e234,0x48e654),(0x48f6f0,0x48f7fc),(0x490750,0x4907dc),(0xa479b0,0xa479c0),(0xa47e40,0xa47e50),(0xa482c0,0xa482d0))
  if unlocked_readiness:regions+=((0x48b8b8,0x48ba3c),(0x5b78d8,0x5b7b10))
  lines=[];entries=[]
  for i,(lo,hi) in enumerate(regions):
   words=struct.unpack('<'+'I'*((hi-lo)//4),mapped(native,lo,hi-lo))
   lines.append('static const uint32_t owned_words_%d[]={%s};'%(i,','.join(hex(x) for x in words)))
   entries.append('{%s,%d,owned_words_%d}'%(hex(lo),len(words),i))
  lines.append('static const struct capture_guard owned_guards[]={'+','.join(entries)+'};')
  lines.append('#define OWNED_GUARDS_COUNT %d'%len(regions))
  lines.append('#define OWNED_SITE_WORDS {'+','.join(hex(x) for x in struct.unpack('<4I',mapped(native,0x48e1f4 if unlocked_readiness else 0x48e25c,16)))+'}')
  (output/'home_sender_owned_guards.h').write_text('\n'.join(lines)+'\n')
  sources.append(HERE/'home_sender_owned_module.c')
 cmd=[str(compiler),'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float','-G0','-fno-builtin','-fno-unwind-tables','-fno-asynchronous-unwind-tables','-I'+str(output),'-shared','-fPIC','-nostdlib','-s','-Oz','-flto','-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections','-Wl,-T,'+str(metadata),'-Wl,--build-id=none,-Bsymbolic,-z,now,--gc-sections,--version-script='+str(exports),*[str(x) for x in sources]]
 if unlocked_readiness:cmd.insert(2,'-DEUFY_OWNED_READINESS=1')
 first=output/'home-sender-owned.so';again=output/'home-sender-owned.repeat.so'
 for target in (first,again):subprocess.run(cmd+['-o',str(target)],check=True)
 assert first.read_bytes()==again.read_bytes();again.unlink()
 inputs=[*sources,HERE/'home_sender_take.h',Path(__file__)]
 if app:inputs += [HERE/'../diagnostic/capture_time_loader.h',output/'home_sender_owned_guards.h']
 record={'sha256':hashlib.sha256(first.read_bytes()).hexdigest(),'bytes':first.stat().st_size,'reproducible':True,'camera_changed':False,'installed':False,'unlocked_readiness_candidate':unlocked_readiness,'startup_opt_in':bool(app),'native_app_sha256':APP_SHA if app else None,'sources':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in inputs}}
 (output/'build.json').write_text(json.dumps(record,indent=2)+'\n');return record
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('compiler',type=Path);p.add_argument('output',type=Path);p.add_argument('--app',type=Path);p.add_argument('--unlocked-readiness',action='store_true');a=p.parse_args();print(json.dumps(build(a.compiler,a.output,a.app,a.unlocked_readiness)))
