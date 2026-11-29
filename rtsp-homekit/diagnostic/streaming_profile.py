#!/usr/bin/env python3
"""Compose the tested RAM instruction layers, never contact or flash a camera.

Only code words belong here. Initialized state (queues, callback formats and
encoder requests) must be handled separately after native initialization.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

HERE = Path(__file__).resolve().parent
STOCK_SHA = '150dde4da3638e0aad8904395bc08df3a4533bf15e411c487c930c8d6f089989'
PROFILES = {'balanced': (1920, 1080, 2000), 'detail': (2304, 1296, 1999)}


def array(source, name):
    match = re.search(r'\b' + name + r'\[\]\s*=\s*\{(.*?)\};', source, re.S)
    if not match:
        raise ValueError(name)
    return [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', match[1])]


def profile(stock, quality='detail', fps=25):
    if type(fps) is not int or fps not in (20, 25):
        raise ValueError('Frame rate must be exactly 20 or 25')
    width, height, rate = PROFILES[quality]
    if hashlib.sha256(stock).hexdigest() != STOCK_SHA:
        raise ValueError('Wrong stock executable')
    live = (HERE / 'live_patch.c').read_text()
    rows = {}

    def add(address, before, after, layer):
        if address in rows or address % 4:
            raise ValueError(f'Duplicate/unaligned patch {address:x}')
        if struct.unpack_from('<I', stock, address-0x400000)[0] != before:
            raise ValueError(f'Stock mismatch {address:x}')
        rows[address] = dict(address=address, before=before, after=after, layer=layer)

    def block(address, source, prefix, layer, overrides=None):
        before, after = array(source, prefix+'_before'), array(source, prefix+'_after')
        if len(before) != len(after):
            raise ValueError(prefix)
        for i, (old, new) in enumerate(zip(before, after)):
            add(address+i*4, old, (overrides or {}).get(i, new), layer)

    for addr, old in zip(array(live, 'addresses'), array(live, 'original')):
        add(addr, old, 0, 'nas-coexistence')
    # Vendor restart notification must retry NAS in this poll, not up to 100s later.
    add(0x4f97a4, 0, 0xafc0003c, 'nas-restart-notification')
    # Card detection has already read/cached the label and configured storage.
    # Defer its synchronous cloud upload to the existing storage-worker retry;
    # startup must not wait for a device-info HTTP request before HomeKit starts.
    # The upload flag is left untouched: this does not fake cloud success.
    add(0x515d30, 0x0c144840, 0, 'defer-startup-sd-report')
    # Main also uploads OTA status before HomeKit_init. Take the existing
    # failed/deferred-report path: clear in-progress, persist retry-needed,
    # and let the vendor's periodic parameter uploader report status later.
    # This neither acknowledges an upload nor bypasses the updater guard.
    add(0x5536cc, 0x0c1513b9, 0x10000029, 'defer-startup-ota-report')
    for addr, new in zip(array(live, 'route_addr'), array(live, 'route_word')):
        add(addr, 0, new, 'homekit-channel1')
    block(0x49aa04, live, 'auto', 'primary-quality-preference')
    add(0x4883dc, 0x24020384, 0x240205dc, 'primary-promotion-rate')
    block(0x615f98, live, 'shared1080', 'shared-'+quality+f'-{fps}fps',
          {23: 0x24020000|width, 27: 0x24020000|height, 41: 0x24020000|rate, 43: 0x24020000|fps})
    add(0x609f50, 0x2c420641, 0x2c4207d1, 'bitrate-ceiling')
    block(0x6159e4, live, 'size1296', 'channel1-dimensions')
    block(0x48a290, live, 'type1296', 'resolution-recognizer')
    block(0x4c0338, live, 'hsv1296_start', 'recorder-dimensions')
    add(0x4c0474, 0x10400020, 0x1040ffb2, 'recorder-dimensions')
    gateway = (HERE/'sensor_fps_gateway.h').read_text()
    # Existing 25 fps profiles retain their exact bytes. The explicit 20 fps
    # profile alone includes the separately emulated command-103 extension.
    overrides = dict(enumerate(array(gateway, 'sensor_gateway20_after'))) if fps == 20 else None
    block(0x6162a0, gateway, 'sensor_gateway', 'sensor-queue', overrides)
    add(0x616388, 0x1000003c, 0x1000ffc7, 'sensor-queue')
    add(0x615340, 0x24040018, 0x24040000|fps, 'sensor-homekit-fps')
    block(0x86a490, (HERE/'motion_gate.h').read_text(), 'motion_gate', 'motion-half-rate')
    add(0x86a270, 0x001718c0, 0x0821a926, 'motion-half-rate')
    add(0x86a274, 0x00172980, 0, 'motion-half-rate')
    audio = (HERE/'audio_pcm_route.h').read_text().split('audio_regions')[0]
    for a, old, new in re.findall(r'\{(0x[0-9a-f]+),(0x[0-9a-f]+),(0x[0-9a-f]+)\}', audio):
        add(int(a, 16), int(old, 16), int(new, 16), 'pcm-transport')
    if quality == 'balanced':
        # Keep the vendor's 1080p dimensions, recognizer and recorder path.
        # Retaining guard-only words gives both variants the same checked area.
        for row in rows.values():
            if row['layer'] in ('channel1-dimensions','resolution-recognizer','recorder-dimensions'):
                row['after'] = row['before']
    result = [rows[a] for a in sorted(rows)]
    candidate = bytearray(stock)
    for r in result:
        struct.pack_into('<I', candidate, r['address']-0x400000, r['after'])
    inverse = bytearray(candidate)
    for r in result:
        struct.pack_into('<I', inverse, r['address']-0x400000, r['before'])
    if bytes(inverse) != stock:
        raise ValueError('Reversal mismatch')
    return result, bytes(candidate)


def header(rows, quality='detail', fps=25):
    if type(fps) is not int or fps not in (20, 25):
        raise ValueError('Frame rate must be exactly 20 or 25')
    by_address = {r['address']: r['after'] for r in rows}
    if by_address.get(0x615340) != 0x24040000|fps or by_address.get(0x616044) != 0x24020000|fps:
        raise ValueError('Profile instructions and declared frame rate disagree')
    width, height, rate = PROFILES[quality]
    return ('/* Generated by streaming_profile.py from guarded source layers. */\n'
            f'#define PROFILE_WIDTH {width}u\n#define PROFILE_HEIGHT {height}u\n#define PROFILE_RATE {rate}u\n#define PROFILE_FPS {fps}u\n'
            'static const struct patch_word {uint32_t address, before, after;} profile_words[]={\n' +
            ''.join('    {0x%08x,0x%08x,0x%08x}, /* %s */\n' %
                    (r['address'], r['before'], r['after'], r['layer']) for r in rows) + '};\n')


def launcher_header(detail, balanced, detail20=None, balanced20=None):
    """One executable carries exact profiles; only their guarded data differs."""
    profiles = [('detail_words', detail), ('balanced_words', balanced)]
    if (detail20 is None) != (balanced20 is None):
        raise ValueError('Both 20 fps profiles are required')
    if detail20 is not None:
        profiles += [('detail20_words', detail20), ('balanced20_words', balanced20)]
    if not detail or any([(r['address'],r['before']) for r in detail] !=
                         [(r['address'],r['before']) for r in rows] for _, rows in profiles):
        raise ValueError('Launcher profiles must guard the same ordered native sites')
    lines=['/* Generated exact launcher profiles. */',
           'struct patch_word {uint32_t address,before,after;};',
           '#define PROFILE_WORD_COUNT %du'%len(detail)]
    if detail20 is not None:
        lines.append('#define PROFILE_HAS_FPS20 1')
    for name,(width,height,rate) in PROFILES.items():
        lines.extend(('#define '+name.upper()+'_WIDTH %du'%width,
                      '#define '+name.upper()+'_HEIGHT %du'%height,
                      '#define '+name.upper()+'_RATE %du'%rate))
    for name,rows in profiles[:2]:
        lines.append('static const struct patch_word '+name+'[]={')
        lines.extend(' {0x%08x,0x%08x,0x%08x},'%(r['address'],r['before'],r['after']) for r in rows)
        lines.append('};')
    if detail20 is not None:
        # Both 20 fps variants change the same twelve words. Store that small
        # delta once, rather than duplicating two complete guarded tables.
        delta=lambda base, changed: [(i,b['after']) for i,(a,b) in enumerate(zip(base,changed)) if a['after']!=b['after']]
        changes=delta(detail,detail20)
        if not changes or changes!=delta(balanced,balanced20):
            raise ValueError('Frame-rate delta must be identical for both quality profiles')
        lines.append('static const struct {unsigned index; uint32_t after;} fps20_delta[]={')
        lines.extend(' {%du,0x%08x},'%(i,word) for i,word in changes)
        lines.extend(('};','static struct patch_word fps20_words[PROFILE_WORD_COUNT];',
                      'static const struct patch_word *profile20_select(const struct patch_word *base){',
                      ' for(unsigned i=0;i<PROFILE_WORD_COUNT;i++)fps20_words[i]=base[i];',
                      ' for(unsigned i=0;i<sizeof(fps20_delta)/sizeof(fps20_delta[0]);i++)',
                      '  fps20_words[fps20_delta[i].index].after=fps20_delta[i].after;',
                      ' return fps20_words;', '}'))
    return '\n'.join(lines)+'\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('stock', type=Path)
    ap.add_argument('destination', type=Path)
    args = ap.parse_args()
    rows, candidate = profile(args.stock.read_bytes())
    args.destination.mkdir(parents=True, exist_ok=True)
    (args.destination/'streaming_profile.h').write_text(header(rows))
    manifest = dict(stock_sha256=STOCK_SHA, words=rows, exact_reversal=True,
                    candidate_sha256=hashlib.sha256(candidate).hexdigest(),
                    startup_validated=False, firmware_image_created=False)
    (args.destination/'profile.json').write_text(json.dumps(manifest, indent=2)+'\n')
    print(json.dumps({k:v for k,v in manifest.items() if k!='words'} | {'word_count':len(rows)}))


if __name__ == '__main__':
    main()
