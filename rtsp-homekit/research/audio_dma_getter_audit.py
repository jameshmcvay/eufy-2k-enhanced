"""Audit the captured kernel DMA getter offline; never access camera hardware.

The driver worker caches a fragment cursor after calling this function. This
audit establishes the separate direct-register read used for capture; it does
not establish microphone continuity or authorize arbitrary MMIO accesses.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path


GETTER_SHA256 = '5b2deabfee41e031ee3225be2aa192564b2d7ff54b575c5bb6395848fb183c7e'
# Pinned native getter already checked against the camera's kernel. Keeping
# this tiny guard here makes candidate construction independent of a private
# capture directory; it is not a kernel payload or a replacement function.
GETTER_WORDS = (
    0x9488006a,0x1100002a,0x00001021,0x24030002,0x11030027,0,
    0x24020001,0x14e2000b,0,0x8c820094,0x8c420000,0x54c00001,
    0xacc20000,0x10a0001e,0,0x8c830094,0x8c630004,0x03e00008,
    0xaca30000,0x14e3000b,0,0x8c820094,0x8c420004,0x54a00001,
    0xaca20000,0x10c00012,0,0x8c830094,0x8c630000,0x03e00008,
    0xacc30000,0x14e0000c,0x00001021,0x10a00004,0,0x8c820094,
    0x8c420004,0xaca20000,0x50c00005,0x00001021,0x8c820094,
    0x8c420000,0xacc20000,0x00001021,0x03e00008,0,
)
GETTER_BYTES = struct.pack('<46I', *GETTER_WORDS)
assert hashlib.sha256(GETTER_BYTES).hexdigest() == GETTER_SHA256


def audit(code):
    if len(code) != 184 or hashlib.sha256(code).hexdigest() != GETTER_SHA256:
        raise ValueError('Unreviewed kernel getter')
    from unicorn import (Uc, UC_ARCH_MIPS, UC_MODE_MIPS32, UC_MODE_LITTLE_ENDIAN,
                         UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE)
    from unicorn.mips_const import (UC_MIPS_REG_A0, UC_MIPS_REG_A1, UC_MIPS_REG_A2,
                                   UC_MIPS_REG_A3, UC_MIPS_REG_RA, UC_MIPS_REG_V0,
                                   UC_MIPS_REG_PC)
    base, handle, registers, stop = 0x2000000, 0x3000000, 0x4000000, 0x5000000
    cases = []
    for state in (0, 1, 2, 3):
        for direction in (1, 2):
            u = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
            for address in (base, handle, registers, stop):
                u.mem_map(address, 4096)
            u.mem_write(base, code)
            u.mem_write(handle+0x6a, struct.pack('<H', state))
            u.mem_write(handle+0x94, struct.pack('<I', registers))
            u.mem_write(registers, struct.pack('<II', 0x123400, 0x567800))
            reads, writes = [], []
            u.hook_add(UC_HOOK_MEM_READ,
                       lambda cpu, access, at, size, value, data: reads.append((at, size)))
            u.hook_add(UC_HOOK_MEM_WRITE,
                       lambda cpu, access, at, size, value, data: writes.append((at, size)))
            for register, value in ((UC_MIPS_REG_A0, handle), (UC_MIPS_REG_A1, 0),
                                    (UC_MIPS_REG_A2, 0), (UC_MIPS_REG_A3, direction),
                                    (UC_MIPS_REG_RA, stop)):
                u.reg_write(register, value)
            u.emu_start(base, stop, count=100)
            assert u.reg_read(UC_MIPS_REG_PC) == stop and not writes
            active = state not in (0, 2)
            offset = 0 if direction == 1 else 4
            expected_reads = [(handle+0x6a, 2)]
            if active:
                expected_reads += [(handle+0x94, 4), (registers+offset, 4)]
            assert reads == expected_reads, reads
            expected = (0x123400 if direction == 1 else 0x567800) if active else 0
            assert u.reg_read(UC_MIPS_REG_V0) == expected
            cases.append({'state': state, 'direction': direction,
                          'register_reads': int(active), 'register_offset': offset if active else None,
                          'memory_writes': len(writes), 'returned': expected})
    return {'kernel_getter_sha256': GETTER_SHA256, 'cases': cases,
            'camera_contacted': False, 'hardware_modified': False,
            'capture_direction': 2, 'capture_register_offset': 4,
            'conclusion': 'For the pinned native getter and null output arguments, capture reads one 32-bit word at channel register base + 4. It does not read the audio driver cached fragment field and performs no stores.',
            'limitations': ['Synthetic register values do not establish hardware progress, ADC sample continuity, or the cause of an existing recording boundary.',
                            'A live observer must independently verify driver/kernel code, channel identity, direction, active state, ring geometry and MMIO address.']}


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('code', type=Path)
    args = p.parse_args()
    print(json.dumps(audit(args.code.read_bytes()), indent=2))
