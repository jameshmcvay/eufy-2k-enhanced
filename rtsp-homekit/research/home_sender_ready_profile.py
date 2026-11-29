#!/usr/bin/env python3
"""Compose opt-in research profiles for the positive Home socket-ready guard.

Outputs launcher headers and a manifest only. Never modifies vendor input,
release defaults or cameras. This is not a flashable firmware image.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'diagnostic'))
from streaming_profile import profile, launcher_header

ADDRESS, BEFORE, AFTER = 0x48e224, 0x0441000d, 0x1c40000d


def compose(stock, quality, fps):
    rows, base = profile(stock, quality, fps)
    if any(row['address'] == ADDRESS for row in rows):
        raise ValueError('Readiness word already belongs to another profile layer')
    offset = ADDRESS - 0x400000
    if struct.unpack_from('<I', base, offset)[0] != BEFORE:
        raise ValueError('Unexpected readiness branch')
    candidate = bytearray(base)
    struct.pack_into('<I', candidate, offset, AFTER)
    rows = sorted(rows + [dict(address=ADDRESS, before=BEFORE, after=AFTER,
                               layer='research-home-socket-positive-ready')],
                  key=lambda row: row['address'])
    assert candidate[:offset] == base[:offset] and candidate[offset+4:] == base[offset+4:]
    return rows, bytes(candidate)


def build(stock_path, output):
    stock = stock_path.read_bytes()
    variants = [(quality, fps) for fps in (25, 20) for quality in ('detail', 'balanced')]
    composed = [compose(stock, quality, fps) for quality, fps in variants]
    text = launcher_header(*(rows for rows, _ in composed))
    report = {'research_only': True, 'camera_contacted': False, 'installed': False,
              'flashable_image': False, 'release_defaults_changed': False,
              'stock_sha256': hashlib.sha256(stock).hexdigest(),
              'branch': {'address': hex(ADDRESS), 'before': hex(BEFORE), 'after': hex(AFTER)},
              'header_sha256': hashlib.sha256(text.encode()).hexdigest(),
              'profiles': [{'quality': quality, 'fps': fps, 'words': len(rows),
                            'composed_executable_sha256': hashlib.sha256(binary).hexdigest()}
                           for (quality, fps), (rows, binary) in zip(variants, composed)],
              'limitations': ['Candidate has offline emulation only; not qualified on hardware.',
                              'Readiness/send races and network work under the mutex remain.',
                              'A launcher built from this header must undergo normal exact-image/runtime admission.']}
    output.mkdir(mode=0o700, parents=False, exist_ok=False)
    (output / 'streaming_launch_profiles.h').write_text(text)
    (output / 'manifest.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stock', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    print(json.dumps(build(args.stock, args.output), indent=2))
