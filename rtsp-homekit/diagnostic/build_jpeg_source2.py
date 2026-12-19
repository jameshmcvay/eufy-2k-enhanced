#!/usr/bin/env python3
"""Build the one-boot JPEG-source routing component; no camera operations."""
import argparse,hashlib,json,struct,subprocess,sys
from pathlib import Path
HERE=Path(__file__).resolve().parent
sys.path.insert(0,str(HERE.parent/'diagnostic'))
from streaming_profile import STOCK_SHA,profile
from build_capture_time_module import elf_symbols
from build_video_early_release import mapped
REGIONS=((0x629a74,0x629a90),(0x629b7c,0x629b88),(0x60ab84,0x60ab9c),
         (0x60a9f4,0x60aa18),(0x60ac18,0x60ac30),(0x60c994,0x60c9b4),
         (0x60cb6c,0x60cba4),(0x629de0,0x629dfc),(0x629ee0,0x629f00),
         (0x82e6d0,0x82e910),(0x83a71c,0x83a8d4),(0x838c2c,0x838d88),
         (0x84fbb4,0x84fd6c),(0x48499c,0x484a64),(0x4ae664,0x4ae9dc),
         (0x4ae9dc,0x4aeb4c),(0x4cd344,0x4cd36c))
EXPORTS=tuple('eufy_js_'+x for x in ('bind','register','start','stop','unbind','preview'))+tuple('eufy_js_'+x+'_bridge' for x in ('bind','register','start','stop','unbind','preview'))+('eufy_jpeg_source2_install','eufy_jpeg_source2_installed','eufy_jpeg_source2_state')

def build(vendor,directory,compiler):
    blob=Path(vendor).read_bytes()
    if hashlib.sha256(blob).hexdigest()!=STOCK_SHA:raise ValueError('Unexpected vendor executable')
    for quality in ('balanced','detail'):
        for fps in (20,25):
            _,patched=profile(blob,quality,fps)
            for start,end in REGIONS:
                if mapped(blob,start,end-start)!=mapped(patched,start,end-start):raise ValueError('Guard conflicts with '+quality+'/'+str(fps))
    directory=Path(directory);directory.mkdir(parents=True,exist_ok=True)
    lines=['/* Exact vendor '+STOCK_SHA+'; generated locally. */']
    for i,(start,end) in enumerate(REGIONS):
        words=struct.unpack('<'+'I'*((end-start)//4),mapped(blob,start,end-start))
        lines.append('static const uint32_t js_guard_%d[]={%s};'%(i,','.join('0x%08x'%x for x in words)))
    lines+=['static const struct capture_guard js_guards[]={']
    lines+=['{0x%x,%d,js_guard_%d},'%(start,(end-start)//4,i) for i,(start,end) in enumerate(REGIONS)]
    lines+=['};','#define JS_GUARD_COUNT %d'%len(REGIONS),'_Static_assert(JS_GUARD_COUNT<32,"Guard bitmap");']
    (directory/'jpeg_source2_guards.h').write_text('\n'.join(lines)+'\n')
    version=directory/'exports.map';version.write_text('{ global: '+'; '.join(EXPORTS)+'; local: *; };\n')
    sources=[HERE/'jpeg_source2_module.c',HERE/'jpeg_source2_bridges.S']
    tracked=[*sources,HERE/'jpeg_source2_route.h',Path(__file__),*[HERE.parent/'diagnostic'/name for name in ('capture_time_loader.h','build_video_early_release.py','build_capture_time_module.py','streaming_profile.py')]]
    hashes={str(p.relative_to(HERE.parent)):hashlib.sha256(p.read_bytes()).hexdigest() for p in tracked}
    args=[str(compiler),'cc','-target','mipsel-linux.3.10-musleabi','-mcpu=mips32r2','-msoft-float','-G0','-fno-builtin','-shared','-fPIC','-nostdlib','-fno-stack-protector','-Os','-s','-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections','-Wl,--build-id=none,-Bsymbolic,-z,now,--gc-sections,--version-script='+str(version),'-I',str(directory),*map(str,sources)]
    output=directory/'jpeg-source2.so';repeat=directory/'jpeg-source2-repeat.so'
    for target in (output,repeat):subprocess.run([*args,'-o',str(target)],check=True)
    result=output.read_bytes()
    if result!=repeat.read_bytes():raise ValueError('Module not reproducible')
    imports,symbols=elf_symbols(result)
    allowed={'getenv','strcmp','readlink','fopen','fgets','fclose','sscanf','mprotect','cacheflush','_exit','pthread_mutex_lock','pthread_mutex_unlock'}
    if imports-allowed or set(symbols)!=set(EXPORTS):raise ValueError('Unexpected module ABI: '+repr((imports,set(symbols))))
    pos=struct.unpack_from('<I',result,28)[0];size,count=struct.unpack_from('<HH',result,42)
    for i in range(count):
        segment=struct.unpack_from('<8I',result,pos+i*size)
        if segment[0]==1 and (segment[4]>segment[5] or segment[1]+segment[4]>len(result) or segment[6]&3==3):raise ValueError('Invalid or writable-executable module segment')
    for p in tracked:
        if hashlib.sha256(p.read_bytes()).hexdigest()!=hashes[str(p.relative_to(HERE.parent))]:raise ValueError('Source changed during build')
    metadata=['/* Generated from this exact module build. */']
    metadata += ['#define JS_OFFSET_'+name.upper()+' 0x%xu'%symbols[name]['offset'] for name in EXPORTS]
    (directory/'jpeg_source2_offsets.h').write_text('\n'.join(metadata)+'\n')
    report={'vendor_sha256':STOCK_SHA,'module_sha256':hashlib.sha256(result).hexdigest(),'bytes':len(result),'reproducible':True,'guards':len(REGIONS),'sources':hashes,'exports':symbols,'imports':sorted(imports),'camera_contacted':False,'scope':'Offline build; packaging, startup validation and hardware acceptance are separate requirements.'}
    (directory/'build-report.json').write_text(json.dumps(report,indent=2)+'\n');return report

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('vendor',type=Path);p.add_argument('directory',type=Path);p.add_argument('--compiler',type=Path,required=True)
    a=p.parse_args();r=build(a.vendor,a.directory,a.compiler);print(json.dumps({k:r[k] for k in ('module_sha256','bytes','reproducible')},indent=2))
