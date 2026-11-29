#!/usr/bin/env python3
"""Build an experimental pre-worker timing module, never install or contact a camera."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
from streaming_profile import STOCK_SHA, profile

HERE = Path(__file__).resolve().parent
REGIONS = (
    (0x60d2f4, 0x60dc78),  # stream acquisition, callback dispatch, release
    (0x60e420, 0x60eed4),  # separate encoder-1 acquisition/dispatch/release
    (0x48746c, 0x487868),  # both HomeKit video callbacks
    (0x5bc718, 0x5bc8a4),  # NAS video callback
    (0x5bf5b0, 0x5bfc6c),  # native video timestamp and packet assembly
    (0x52b480, 0x52b628),  # wall clock helper
    (0x82e404, 0x82e504),  # raw-clock origin/rebase
    (0x832950, 0x83296c),  # IMP clock entry
    (0x83ac6c, 0x83b330),  # stream/pack metadata layout
    (0x838f44, 0x839570),  # source timestamp propagation
)
IMPORTS = {'getenv', 'strcmp', 'sscanf', 'readlink', 'fopen', 'fgets', 'fclose',
           'mprotect', 'cacheflush', 'write', '_exit', 'memset', 'memcpy', 'memcmp'}
SOURCES = ('capture_time_probe.c', 'capture_time_bridge.S', 'capture_time_loader.h', 'capture_time_sites.h',
           'capture_time_module.c', 'build_capture_time_module.py')
EXPORTS = ('eufy_source_bridge','eufy_wall_bridge','eufy_home_wall_bridge',
           'eufy_capture_time_init','eufy_capture_select','eufy_capture_wall',
           'eufy_capture_epoch_state','eufy_capture_homekit_enabled','eufy_capture_recording_callback','eufy_capture_recording_bind')


def sha(blob):
    return hashlib.sha256(blob).hexdigest()


def elf_symbols(blob):
    """Read the dynamic ABI without adding a host reverse-engineering dependency."""
    if blob[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<HH',blob,16) != (3,8):
        raise ValueError('Expected a little-endian MIPS ELF32 shared object')
    phoff,shoff=struct.unpack_from('<II',blob,28)
    phsize,phcount,shsize,shcount=struct.unpack_from('<4H',blob,42)
    if phsize!=32 or shsize!=40:raise ValueError('Unsupported ELF headers')
    loads=[struct.unpack_from('<8I',blob,phoff+i*phsize) for i in range(phcount)]
    if not any(p[0]==1 and p[1]==0 and p[2]==0 for p in loads):
        raise ValueError('Module needs a file-offset-zero load mapping for runtime inspection')
    sections=[struct.unpack_from('<10I',blob,shoff+i*shsize) for i in range(shcount)]
    dynamic=[s for s in sections if s[1]==11]
    if len(dynamic)!=1:raise ValueError('Expected exactly one dynamic symbol table')
    symbols=dynamic[0];strings=sections[symbols[6]]
    if symbols[9]!=16 or symbols[5]%16:raise ValueError('Unsupported symbol size')
    imports=set();exports={}
    for at in range(symbols[4],symbols[4]+symbols[5],16):
        name,value,size,info,visibility,section=struct.unpack_from('<IIIBBH',blob,at)
        start=strings[4]+name
        if not strings[4]<=start<strings[4]+strings[5]:raise ValueError('Invalid symbol name')
        text=blob[start:blob.index(0,start,strings[4]+strings[5])].decode()
        if not text:continue
        if not section:imports.add(text)
        elif info>>4 in (1,2):
            if visibility&3:raise ValueError('Unexpected hidden dynamic export')
            exports[text]={'offset':value,'bytes':size,'type':info&15}
    return imports,exports


def verify_layout(blob, exports, constructor_name='eufy_capture_time_init'):
    """Require bounded RX functions, RW state, and the actual loader constructor."""
    phoff=struct.unpack_from('<I',blob,28)[0]
    phcount=struct.unpack_from('<H',blob,44)[0]
    headers=[struct.unpack_from('<8I',blob,phoff+i*32) for i in range(phcount)]
    loads=[p for p in headers if p[0]==1]
    for p in loads:
        if p[4]>p[5] or p[1]+p[4]>len(blob) or p[2]+p[5]>0xffffffff or p[6]&3==3:
            raise ValueError('Invalid or writable-executable load segment')
    for name,meta in exports.items():
        data=name in ('eufy_capture_epoch_state','eufy_capture_homekit_enabled','eufy_capture_recording_callback')
        expected_type,expected_flags=(1,6) if data else (2,5)
        at,size=meta['offset'],meta['bytes']
        if meta['type']!=expected_type or not size or at&3 or (data and size!=4):
            raise ValueError('Unexpected export layout: '+name)
        if not any(p[2]<=at and at+size<=p[2]+p[5] and p[6]==expected_flags for p in loads):
            raise ValueError('Export outside expected load permissions: '+name)
    dynamic=[p for p in headers if p[0]==2]
    if len(dynamic)!=1:raise ValueError('Expected one dynamic segment')
    p=dynamic[0]
    tags=dict(struct.unpack_from('<II',blob,at) for at in range(p[1],p[1]+p[4],8))
    if tags.get(27)!=4 or any(tags.get(t) for t in (12,13,26,28)):
        raise ValueError('Expected only one init-array constructor')
    address=tags.get(25,-1)
    for p in loads:
        if p[2]<=address and address+4<=p[2]+p[4]:
            constructor=struct.unpack_from('<I',blob,p[1]+address-p[2])[0]
            if constructor!=exports[constructor_name]['offset']:
                raise ValueError('Wrong init-array constructor')
            break
    else:raise ValueError('Unmapped init-array constructor')
    return max(p[2]+p[5] for p in loads)


def guard_header(stock):
    if sha(stock) != STOCK_SHA:
        raise ValueError('Unsupported stock executable')
    # The pre-main loader must accept both existing streaming profiles unchanged.
    for quality in ('balanced', 'detail'):
        _, image = profile(stock, quality)
        for start, end in REGIONS:
            if image[start-0x400000:end-0x400000] != stock[start-0x400000:end-0x400000]:
                raise ValueError('Timing guard conflicts with streaming profile')
    lines = ['/* Generated from exact stock SHA-256 '+STOCK_SHA+'. */']
    for i, (start, end) in enumerate(REGIONS):
        words = struct.unpack('<'+'I'*((end-start)//4), stock[start-0x400000:end-0x400000])
        lines.append('static const uint32_t capture_guard_%d[]={%s};' %
                     (i, ','.join('0x%08x' % w for w in words)))
    lines.append('static const struct capture_guard capture_guards[]={')
    lines += ['{0x%x,%d,capture_guard_%d},' % (start, (end-start)//4, i)
              for i, (start, end) in enumerate(REGIONS)]
    lines += ['};', '#define CAPTURE_GUARDS_COUNT %d' % len(REGIONS),
              '_Static_assert(CAPTURE_GUARDS_COUNT<32,"Guard bitmap capacity");']
    return '\n'.join(lines)+'\n'


def build(stock_path, destination, compiler=None):
    stock = stock_path.read_bytes()
    header = guard_header(stock)
    source_before = {name:sha((HERE/name).read_bytes()) for name in SOURCES}
    destination.mkdir(parents=True, exist_ok=True)
    (destination/'capture_time_guards.h').write_text(header)
    exports_map=destination/'capture_time_exports.map'
    exports_map.write_text('{ global: '+ '; '.join(EXPORTS)+'; local: *; };\n')
    command = [str(compiler or HERE/'work/zig-aarch64-macos-0.14.1/zig'), 'cc',
               '-target', 'mipsel-linux.3.10-musleabi', '-mcpu=mips32r2', '-msoft-float',
               '-G0', '-fno-builtin', '-shared', '-fPIC', '-nostdlib', '-Os', '-Wall', '-Wextra', '-Werror',
               '-ffunction-sections', '-fdata-sections', '-s', '-DCAPTURE_SHARED=1',
               '-Wl,--build-id=none,-Bsymbolic,-z,now,--gc-sections,--version-script='+str(exports_map), '-I', str(destination),
               *[str(HERE/name) for name in ('capture_time_probe.c','capture_time_bridge.S','capture_time_module.c')]]
    output = destination/'capture-time-probe-v2.so'
    repeat = destination/'capture-time-probe-v2.repeat.so'
    for path in (output, repeat):
        result = subprocess.run(command+['-o', str(path)], capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError('Timing module compilation failed:\n'+result.stderr)
    if output.read_bytes() != repeat.read_bytes():
        raise ValueError('Module rebuild differed')
    repeat.unlink()
    imports,exports=elf_symbols(output.read_bytes())
    if not imports <= IMPORTS:
        raise ValueError('Unreviewed module imports: '+','.join(sorted(imports-IMPORTS)))
    if set(exports)!=set(EXPORTS):raise ValueError('Unexpected public module ABI')
    limit=verify_layout(output.read_bytes(),exports)
    if struct.unpack_from('<I',stock,0x4774a8-0x400000)[0]!=0x27bdfee8:
        raise ValueError('Native main entry guard changed')
    layout=['/* Generated from the verified module dynamic ABI. */',
            '#define CAPTURE_MAIN_ENTRY 0x4774a8u', '#define CAPTURE_MAIN_WORD 0x27bdfee8u',
            '#define CAPTURE_MODULE_LIMIT 0x%xu'%limit]
    for name,meta in sorted(exports.items()):
        layout.append('#define CAPTURE_OFFSET_'+name+' 0x%xu'%meta['offset'])
        layout.append('#define CAPTURE_SIZE_'+name+' %du'%meta['bytes'])
    blob=output.read_bytes()
    phoff=struct.unpack_from('<I',blob,28)[0]
    loads=[struct.unpack_from('<8I',blob,phoff+i*32)
           for i in range(struct.unpack_from('<H',blob,44)[0])]
    layout.append('#define CAPTURE_MODULE_LOADS(X) '+ ' '.join(
        'X(0x%xu,0x%xu,0x%xu,0x%xu,%du)'%(p[2],p[4],p[5],p[1],p[6])
        for p in loads if p[0]==1))
    (destination/'capture_time_layout.h').write_text('\n'.join(layout)+'\n')
    sources = {name:sha((HERE/name).read_bytes()) for name in SOURCES}
    if sources != source_before:
        raise ValueError('Timing sources changed during compilation')
    report = {'schema':1, 'experimental':True, 'stock_sha256':STOCK_SHA,
              'module_sha256':sha(output.read_bytes()), 'bytes':output.stat().st_size,
              'source_sha256':sources, 'guard_bytes':sum(b-a for a,b in REGIONS),
              'imports':sorted(imports), 'exports':exports, 'reproducible':True,
              'camera_contacted':False, 'included_in_firmware':False, 'hardware_validated':False}
    (destination/'build.json').write_text(json.dumps(report, indent=2)+'\n')
    return output, report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stock', type=Path)
    parser.add_argument('--output', type=Path, default=HERE/'work/capture-time-module')
    args = parser.parse_args()
    _, report = build(args.stock, args.output)
    print(json.dumps(report, indent=2))
