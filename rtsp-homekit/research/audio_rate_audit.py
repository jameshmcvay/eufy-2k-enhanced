#!/usr/bin/env python3
"""Offline exact-firmware audio rate evidence and native SetPubAttr emulation.
Does not contact a camera or execute firmware on the host CPU. Requires Unicorn.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

APP_SHA = '150dde4da3638e0aad8904395bc08df3a4533bf15e411c487c930c8d6f089989'
DRIVER_SHA = '34bb9693f9b8731b6dec82fee5b79febebca63eba7f6f426993dfd5246ced837'

def checked(path, expected):
    data = Path(path).read_bytes()
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError('Unreviewed firmware digest; no audit performed')
    return data

def segments(data):
    off = struct.unpack_from('<I', data, 28)[0]
    size, count = struct.unpack_from('<HH', data, 42)
    for i in range(count):
        kind, at, va, _, length, memory, *_ = struct.unpack_from('<8I', data, off+i*size)
        if kind == 1:
            yield at, va, length, memory

def mapped(data, address, length):
    for at, va, size, _ in segments(data):
        if va <= address and address+length <= va+size:
            return data[at+address-va:at+address-va+length]
    raise ValueError('Unmapped firmware range')

def section(data, wanted):
    off = struct.unpack_from('<I', data, 32)[0]
    size, count, index = struct.unpack_from('<HHH', data, 46)
    sections = [struct.unpack_from('<10I', data, off+i*size) for i in range(count)]
    names = sections[index]
    names = data[names[4]:names[4]+names[5]]
    for entry in sections:
        if names[entry[0]:].split(b'\0', 1)[0].decode() == wanted:
            return data[entry[4]:entry[4]+entry[5]]
    raise ValueError('Missing ELF section')

def attributes(app, rate, samples):
    from unicorn import Uc, UC_ARCH_MIPS, UC_MODE_MIPS32, UC_MODE_LITTLE_ENDIAN, UC_HOOK_CODE
    from unicorn.mips_const import (UC_MIPS_REG_A0, UC_MIPS_REG_A1, UC_MIPS_REG_V0,
                                   UC_MIPS_REG_SP, UC_MIPS_REG_RA, UC_MIPS_REG_PC)
    u = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
    u.mem_map(0x400000, 0x1000000)
    for at, va, size, _ in segments(app):
        u.mem_write(va, app[at:at+size])
    buf, stack, stop = 0x2000000, 0x2010000, 0x2020000
    for a in (buf, stack, stop): u.mem_map(a, 4096)
    u.mem_write(buf, struct.pack('<6I', rate, 16, 1, 40, samples, 1))
    def hook(cpu, address, _size, _data):
        if address == stop:
            cpu.emu_stop()
        elif address in (0x82d110, 0x82d484): # logging only
            cpu.reg_write(UC_MIPS_REG_V0, 0)
            cpu.reg_write(UC_MIPS_REG_PC, cpu.reg_read(UC_MIPS_REG_RA))
    u.hook_add(UC_HOOK_CODE, hook)
    for register, value in ((UC_MIPS_REG_A0,1),(UC_MIPS_REG_A1,buf),
                            (UC_MIPS_REG_SP,stack+2048),(UC_MIPS_REG_RA,stop)):
        u.reg_write(register,value)
    u.emu_start(0x857c80, 0, count=2000)
    assert u.reg_read(UC_MIPS_REG_PC) == stop
    accepted = u.reg_read(UC_MIPS_REG_V0) == 0
    return {'rate':rate,'requested_samples':samples,'accepted':accepted,
            'internal_samples':struct.unpack('<6I',u.mem_read(buf,24))[4] if accepted else None}

def homekit_rates(app):
    from unicorn import Uc, UC_ARCH_MIPS, UC_MODE_MIPS32, UC_MODE_LITTLE_ENDIAN
    from unicorn.mips_const import UC_MIPS_REG_A0, UC_MIPS_REG_V0, UC_MIPS_REG_SP, UC_MIPS_REG_RA, UC_MIPS_REG_PC
    u = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
    u.mem_map(0x400000,0x1000000)
    for at,va,size,_ in segments(app): u.mem_write(va,app[at:at+size])
    stack,stop=0x2000000,0x2010000
    u.mem_map(stack,4096);u.mem_map(stop,4096)
    result={}
    for name,address in (('live',0x6a6fd0),('recording',0x663408)):
        rates=[]
        for mask,rate in ((1,8000),(2,16000),(4,24000),(8,32000),(16,44100),(32,48000)):
            u.reg_write(UC_MIPS_REG_A0,mask);u.reg_write(UC_MIPS_REG_SP,stack+2048);u.reg_write(UC_MIPS_REG_RA,stop)
            u.emu_start(address,stop,count=200)
            assert u.reg_read(UC_MIPS_REG_PC)==stop
            if u.reg_read(UC_MIPS_REG_V0): rates.append(rate)
        result[name]=rates
    assert result=={'live':[8000,16000,24000],'recording':[8000,16000,24000,32000,44100,48000]}
    assert mapped(app,0x911480,4)==bytes((0,1,1,2))
    assert mapped(app,0x9114c4,4)==bytes((0,1,1,2))
    assert struct.unpack('<II',mapped(app,0x911488,8))==(3,0x911480)
    assert struct.unpack('<II',mapped(app,0x9114d4,8))==(3,0x9114c4)
    assert struct.unpack('<II',mapped(app,0x9114cc,8))==(8,0x9114c4)
    return {'native_sdk_supported_rates':result,'vendor_live_rate_mask':2,
            'vendor_recording_rate_mask':2,'vendor_advertised_rates':[16000],
            'live_parameters_address':'0x911480','recording_parameters_address':'0x9114c4',
            'recording_aac_lc_descriptor_present':True,'recording_aac_lc_descriptor_selected':False,
            'advertisement_changed':False}

def audit(app_path, driver_path):
    app = checked(app_path, APP_SHA)
    driver = checked(driver_path, DRIVER_SHA)
    ro = section(driver,'.rodata')
    rates = list(struct.unpack_from('<8I',ro,0x160))
    codes = list(struct.unpack_from('<8I',ro,0x180))
    clocks = list(struct.unpack_from('<12I',ro,0x2d0))
    defaults = struct.unpack('<6I', mapped(app,0xb36e1c,24))
    assert defaults == (16000,16,1,40,480,1)
    assert mapped(app,0x6196d0,4) == struct.pack('<I',0x24053e80)
    checks = [attributes(app,rate,samples) for rate,samples in
              ((16000,480),(32000,480),(32000,960),(48000,480),(48000,1440))]
    assert [x['accepted'] for x in checks] == [True,False,True,True,True]
    assert [x['internal_samples'] for x in checks] == [640,None,1280,1920,1920]
    return {'offline_only':True,'higher_rate_hardware_tested':False,
            'codec_rate_codes':dict(zip(rates,codes)), 'i2s_clock_table_rates':clocks,
            'homekit':homekit_rates(app),
            'native_defaults':{'rate':defaults[0],'bits':defaults[1],'samples_per_frame':defaults[4]},
            'shared_native_aac_init_rate':16000,'native_SetPubAttr_cases':checks,
            'pcm_30ms_bytes':{rate:rate*30//1000*2 for rate in (16000,32000,48000)},
            'current_transport_limit_bytes':1024,'stock_receiver_limit_bytes':1280}

if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('home_security')
    parser.add_argument('audio_ko')
    args=parser.parse_args()
    print(json.dumps(audit(args.home_security,args.audio_ko),indent=2))
