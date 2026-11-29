#!/usr/bin/env python3
"""Build an offline-only early-release ELF. No camera or firmware operations."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import struct
import sys

from streaming_profile import STOCK_SHA as APP_SHA

HERE = Path(__file__).resolve().parent
REGIONS = ((0x60cc20, 0x60ce34), (0x60d7c0, 0x60db40),
           (0x60db50, 0x60dc78), (0x83b33c, 0x83b430),
           (0x8359e4, 0x835ad4), (0x88254c, 0x882598))


def checked(path, expected):
    blob = Path(path).read_bytes()
    if hashlib.sha256(blob).hexdigest() != expected:
        raise ValueError('Unreviewed vendor executable')
    return blob


def mapped(blob, address, length):
    offset = struct.unpack_from('<I', blob, 28)[0]
    size, count = struct.unpack_from('<HH', blob, 42)
    for i in range(count):
        kind, at, va, _, extent, *_ = struct.unpack_from('<8I', blob, offset + i * size)
        if kind == 1 and va <= address and address + length <= va + extent:
            return blob[at + address - va:at + address - va + length]
    raise ValueError('Unmapped vendor instruction range')


def guard_header(stock):
    lines = ['/* Generated from exact vendor SHA256 ' + APP_SHA + '. */']
    for i, (start, end) in enumerate(REGIONS):
        words = struct.unpack('<' + 'I' * ((end - start) // 4), mapped(stock, start, end - start))
        lines.append('static const uint32_t early_guard_%d[]={%s};' %
                     (i, ','.join('0x%08x' % w for w in words)))
    lines.append('static const struct capture_guard early_guards[]={')
    lines += ['{0x%x,%d,early_guard_%d},' % (start, (end - start) // 4, i)
              for i, (start, end) in enumerate(REGIONS)]
    lines += ['};', '#define EARLY_GUARDS_COUNT %d' % len(REGIONS),
              '_Static_assert(EARLY_GUARDS_COUNT<32,"Guard bitmap capacity");']
    return '\n'.join(lines) + '\n'


def build_shared(stock_path, directory, compiler=None):
    stock = checked(stock_path, APP_SHA)
    sys.path.insert(0, str(HERE.parent / 'diagnostic'))
    from build_capture_time_module import elf_symbols
    from streaming_profile import profile
    for quality in ('balanced', 'detail'):
        _, image = profile(stock, quality)
        for start, end in REGIONS:
            if mapped(image, start, end - start) != mapped(stock, start, end - start):
                raise ValueError('Early-release guard conflicts with streaming profile')
    directory.mkdir(parents=True, exist_ok=True)
    (directory / 'early_release_guards.h').write_text(guard_header(stock))
    exports = ('eufy_early_clock_bridge', 'eufy_early_finish_bridge',
        'eufy_early_prepare', 'eufy_early_finish', 'eufy_early_install', 'eufy_early_installed',
        'eufy_early_frames', 'eufy_early_late_frames', 'eufy_early_release_errors')
    version = directory / 'early-release.map'
    version.write_text('{ global: ' + '; '.join(exports) + '; local: *; };\n')
    sources = [HERE / name for name in ('video_early_release.c', 'video_early_release.S',
               'video_early_release_startup.c')]
    tracked = [*sources, HERE / 'video_early_release_gate.h', Path(__file__),
               HERE.parent / 'diagnostic/capture_time_loader.h']
    before = {str(p.relative_to(HERE.parent)): hashlib.sha256(p.read_bytes()).hexdigest() for p in tracked}
    zig = compiler or HERE / 'work/zig-aarch64-macos-0.14.1/zig'
    args = [str(zig), 'cc', '-target', 'mipsel-linux.3.10-musleabi', '-mcpu=mips32r2',
        '-msoft-float', '-G0', '-fno-builtin', '-shared', '-fPIC', '-nostdlib',
        '-fno-stack-protector', '-Os', '-s', '-Wall', '-Wextra', '-Werror',
        '-ffunction-sections', '-fdata-sections', '-DEARLY_SHARED=1',
        '-Wl,--build-id=none,-Bsymbolic,-z,now,--gc-sections,--version-script=' + str(version),
        '-I', str(directory), *map(str, sources)]
    output, repeat = directory / 'video-early-release.so', directory / 'video-early-release-repeat.so'
    for target in (output, repeat):
        run = subprocess.run([*args, '-o', str(target)], capture_output=True, text=True)
        if run.returncode:raise RuntimeError(run.stderr)
    blob = output.read_bytes()
    if blob != repeat.read_bytes():raise ValueError('Module rebuild differs')
    imports, symbols = elf_symbols(blob)
    allowed = {'getenv', 'strcmp', 'readlink', 'fopen', 'fgets', 'fclose', 'sscanf',
               'dlsym', 'mprotect', 'cacheflush'}
    if imports - allowed or set(symbols) != set(exports):raise ValueError('Unexpected shared ABI')
    phoff = struct.unpack_from('<I', blob, 28)[0]
    loads = [struct.unpack_from('<8I', blob, phoff + i * 32)
             for i in range(struct.unpack_from('<H', blob, 44)[0])]
    for p in loads:
        if p[0] == 1 and (p[4] > p[5] or p[1] + p[4] > len(blob) or p[6] & 3 == 3):
            raise ValueError('Invalid or writable-executable module segment')
    for name, sym in symbols.items():
        data = name in ('eufy_early_installed', 'eufy_early_frames',
                       'eufy_early_late_frames', 'eufy_early_release_errors')
        if sym['type'] != (1 if data else 2) or not sym['bytes'] or sym['offset'] & 3:
            raise ValueError('Unexpected exported symbol layout')
        if not any(p[0] == 1 and p[6] == (6 if data else 5) and p[2] <= sym['offset'] and
                   sym['offset'] + sym['bytes'] <= p[2] + p[5] for p in loads):
            raise ValueError('Export outside its permitted segment')
    after = {str(p.relative_to(HERE.parent)): hashlib.sha256(p.read_bytes()).hexdigest() for p in tracked}
    if before != after:raise ValueError('Sources changed during build')
    report = dict(vendor_sha256=APP_SHA, sha256=hashlib.sha256(blob).hexdigest(), bytes=len(blob),
        reproducible=True, sources=before, imports=sorted(imports), exports=symbols,
        guard_bytes=sum(end - start for start, end in REGIONS),
        explicit_initializer=True, automatically_installed=False,
        camera_contacted=False, firmware_generated=False,
        scope='PIC module with explicit pre-worker initializer, no automatic constructor. '
              'Caller must install capture-time first, retain this module and abort startup '
              'on rejection. Not integrated into the firmware launcher or a camera trial.')
    (directory / 'build.json').write_text(json.dumps(report, indent=2) + '\n')
    return output, report


def build(directory):
    directory.mkdir(parents=True, exist_ok=True)
    linker = directory / 'early-release.ld'
    linker.write_text('SECTIONS { . = 0x04000000; .text : { *(.text*) } '
        '.rodata : { *(.rodata*) } .data : { *(.data*) } .bss : { *(.bss*) } }\n')
    zig = HERE.parent / 'diagnostic/work/zig-aarch64-macos-0.14.1/zig'
    sources = [HERE / 'video_early_release.c', HERE / 'video_early_release.S']
    args = [str(zig), 'cc', '-target', 'mipsel-linux.3.10-musleabi',
        '-mcpu=mips32r2', '-msoft-float', '-G0', '-fno-pic', '-fno-stack-protector',
        '-nostdlib', '-static', '-Os', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wl,--build-id=none,-T,' + str(linker) + ',-e,eufy_early_clock_bridge',
        *map(str, sources)]
    output = directory / 'video-early-release.elf'
    repeat = directory / 'video-early-release-repeat.elf'
    for target in (output, repeat):
        subprocess.run([*args, '-o', str(target)], check=True, capture_output=True)
    blob = output.read_bytes()
    assert blob == repeat.read_bytes()
    symbols = {s['name']: s['vaddr'] for s in json.loads(
        subprocess.check_output(['rabin2', '-sj', output]))['symbols']}
    required = ('eufy_early_clock_bridge', 'eufy_early_finish_bridge',
                'eufy_early_prepare', 'eufy_early_finish')
    assert all(name in symbols for name in required)
    report = dict(sha256=hashlib.sha256(blob).hexdigest(), bytes=len(blob),
        reproducible=True, symbols={name: symbols[name] for name in required},
        sources={p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                 for p in [*sources, Path(__file__)]},
        camera_contacted=False, firmware_generated=False,
        scope='Fixed-address ELF for instruction emulation only; no loader, '
              'constructor, guarded patch transaction, restoration or hardware validation.')
    (directory / 'build.json').write_text(json.dumps(report, indent=2) + '\n')
    return output, report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--shared', action='store_true')
    parser.add_argument('--firmware', type=Path)
    args = parser.parse_args()
    if args.shared and not args.firmware:parser.error('--shared requires --firmware')
    print(json.dumps((build_shared(args.firmware, args.output) if args.shared else build(args.output))[1], indent=2))
