"""Run the built module with the vendor program's own motor code in an emulator.

Needs Unicorn and pyelftools. No camera is contacted, and the vendor program never
runs on this computer's processor. Only its library calls and the motor driver are
simulated; every instruction between them is the real one.
"""
import argparse
import struct
from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection
from unicorn import Uc, UcError, UC_ARCH_MIPS, UC_HOOK_CODE, UC_MODE_LITTLE_ENDIAN, UC_MODE_MIPS32
from unicorn.mips_const import *

BASE,STACK,SCRATCH,RETURN,STUBS=0x20000000,0x7f000000,0x30000000,0x31000000,0x32000000
MAGIC=0x315a5450
STATUS,BY,TO,STOP=range(4)
OK,PARKED,BUSY,FAILED,INVALID=range(5)
VENDOR='/system/bin/home_security'


class Motor:
    """The driver as disassembled: relative moves, an exact step count, status 0 at rest."""
    def __init__(self):self.x,self.y,self.speed,self.log=1950,375,900,[];self.goal=None;self.foreign=False
    def advance(self,ms):
        if self.goal is None:return
        steps=self.speed*ms/1000
        def toward(a,b):return b if abs(b-a)<=steps else a+steps*(1 if b>a else -1)
        self.x,self.y=toward(self.x,self.goal[0]),toward(self.y,self.goal[1])
        if (self.x,self.y)==self.goal:self.goal=None
    def settle(self):self.x,self.y=int(self.x),int(self.y)


class Machine:
    def __init__(self,app,module,threads=1,executable=VENDOR,damage=None):
        self.motor=Motor();self.output=b'';self.requests=[];self.replies=[];self.clock=0;self.saves=0;self.flip=0;self.notices=0
        self.threads,self.executable=threads,executable;self.exit=None;self.started=[];self.stop=None;self.unknown=set();self.files={}
        self.home=[];self.wish=True;self.place=(1950,375);self.app_on=1;self.level=None;self.levels=[];self.after=None
        u=self.u=Uc(UC_ARCH_MIPS,UC_MODE_MIPS32|UC_MODE_LITTLE_ENDIAN)
        self.handlers={}
        with open(app,'rb') as f:self.load(ELFFile(f),0)
        u.mem_map(STACK,0x100000);u.mem_map(SCRATCH,0x10000);u.mem_map(RETURN,0x1000);u.mem_map(STUBS,0x10000)
        with open(module,'rb') as f:self.load_module(ELFFile(f))
        if damage:u.mem_write(damage,b'\1\2\3\4')
        self.before=bytes(u.mem_read(0x5aff24,16))
        u.hook_add(UC_HOOK_CODE,self.code)

    def load(self,elf,base):
        segments=[p for p in elf.iter_segments() if p['p_type']=='PT_LOAD']
        low=min(p['p_vaddr'] for p in segments)&~0xfff;high=max(p['p_vaddr']+p['p_memsz'] for p in segments)+0xfff&~0xfff
        self.u.mem_map(base+low,high-low)
        for p in segments:self.u.mem_write(base+p['p_vaddr'],p.data())
        if not base:
            # Calls into libraries go through 16-byte entries after a 32-byte header.
            calls=elf.get_section_by_name('.rel.plt');symbols=elf.get_section(calls['sh_link']);plt=elf.get_section_by_name('.plt')['sh_addr']+32
            for i,r in enumerate(calls.iter_relocations()):self.handlers[plt+16*i]=symbols.get_symbol(r['r_info_sym']).name

    def load_module(self,elf):
        self.load(elf,BASE);symbols=list(elf.get_section_by_name('.dynsym').iter_symbols());address={}
        for i,s in enumerate(symbols):
            if s['st_shndx']=='SHN_UNDEF' and s.name:address[i]=STUBS+i*16;self.handlers[address[i]]=s.name
            else:address[i]=BASE+s['st_value']
        self.init=next(BASE+s['st_value'] for s in symbols if s.name=='ptz_init')
        tags={t['d_tag']:t['d_val'] for t in elf.get_section_by_name('.dynamic').iter_tags()}
        got=BASE+tags['DT_PLTGOT']
        for i in range(tags['DT_MIPS_LOCAL_GOTNO']):self.word(got+4*i,self.word(got+4*i)+BASE if i>1 else 0)
        for k,i in enumerate(range(tags['DT_MIPS_GOTSYM'],tags['DT_MIPS_SYMTABNO'])):self.word(got+4*(tags['DT_MIPS_LOCAL_GOTNO']+k),address[i])
        for section in elf.iter_sections():
            if isinstance(section,RelocationSection):
                for r in section.iter_relocations():
                    if r['r_info_type']==3:
                        at=BASE+r['r_offset'];self.word(at,self.word(at)+(address[r['r_info_sym']] if r['r_info_sym'] else BASE))
                    elif r['r_info_type']==127:self.word(BASE+r['r_offset'],address[r['r_info_sym']])

    def word(self,at,value=None):
        if value is None:return struct.unpack('<I',self.u.mem_read(at,4))[0]
        self.u.mem_write(at,struct.pack('<I',value&0xffffffff))
    def text(self,at):
        out=b''
        while not out.endswith(b'\0'):out+=bytes(self.u.mem_read(at+len(out),1))
        return out[:-1].decode()

    def code(self,u,address,size,_):
        if address==self.stop:u.emu_stop();return
        if address==0x62d0e0:self.notices+=1 # A vendor function: let it run, but count it.
        if address==0x53ba78:
            # Saving the position rewrites a settings file; its format is the vendor's business.
            self.saves+=1;self.finish(0);return
        if address==0x472b68:
            # The vendor's create_thread: note what it would start.
            self.started.append((u.reg_read(UC_MIPS_REG_A0),u.reg_read(UC_MIPS_REG_A1)));self.finish(0);return
        if address in (0x52cd58,0x53045c,0x472cc8):self.finish(0);return # A saved setting, timers, queues.
        if address==0x85b384:
            # The audio library's own volume function: device, channel, level.
            self.levels.append(u.reg_read(UC_MIPS_REG_A2));self.finish(0);return
        if address==0x5ae648:self.finish(0);return # Lens light scene message.
        name=self.handlers.get(address)
        if name:
            args=[u.reg_read(r) for r in (UC_MIPS_REG_A0,UC_MIPS_REG_A1,UC_MIPS_REG_A2,UC_MIPS_REG_A3)]
            method=getattr(self,'c_'+name,None)
            if method is None:self.unknown.add(name)
            self.finish(method(*args[:method.__code__.co_argcount-1]) if method else 0)
    def finish(self,value):
        u=self.u;u.reg_write(UC_MIPS_REG_V0,(value or 0)&0xffffffff);u.reg_write(UC_MIPS_REG_PC,u.reg_read(UC_MIPS_REG_RA))
    def call(self,address,limit=0):
        u=self.u;u.reg_write(UC_MIPS_REG_SP,STACK+0xf0000);u.reg_write(UC_MIPS_REG_RA,RETURN);u.reg_write(UC_MIPS_REG_T9,address);u.reg_write(UC_MIPS_REG_A0,0)
        u.emu_start(address,RETURN,count=limit)

    # Library functions, as far as the module and the vendor's motor code use them.
    def c_readlink(self,path,out,size):data=self.executable.encode();self.u.mem_write(out,data);return len(data)
    def c_strcmp(self,a,b):return 0 if self.text(a)==self.text(b) else 1
    def c_fopen(self,path):
        lines={'/proc/self/status':['Name:\tx\n',f'Threads:\t{self.threads}\n'],
               '/proc/self/maps':[f'00400000-00b29000 r-xp 00000000 1f:05 12 {VENDOR}\n'],
               '/data/eufy-ptz-state/park':[] if self.wish else None,
               '/data/eufy-ptz-state/microphone':None if self.level is None else [self.level],
               '/userdata/user_info/homekit_resume.ini':self.home_file()}.get(self.text(path))
        if lines is None:return 0
        self.files[1]=lines;return 1
    def home_file(self):
        # (milliseconds since the session began, Home's switch; None while the file is being rewritten)
        on=1
        for at,value in self.home:
            if self.clock-self.began>=at:on=value
        return ['\n','[resumeinfo]\n']+([] if on is None else ['bind_type                      = 3\n',f'camera_onoff_status            = {on}\n'])
    def c_fgets(self,out,size,_):
        if not self.files[1]:return 0
        self.u.mem_write(out,self.files[1].pop(0).encode()+b'\0');return out
    def c_fclose(self):return 0
    def c_sscanf(self,line,format_,a,b):
        text=self.text(line);f=self.text(format_)
        if f.startswith('Threads'):
            if not text.startswith('Threads:'):return 0
            self.word(a,int(text.split()[1]));return 1
        if f=='%d':
            try:self.word(a,int(text));return 1
            except ValueError:return 0
        if 'camera_onoff' in f:
            assert f==' camera_onoff_status = %d'
            if not text.startswith('camera_onoff_status'):return 0
            self.word(a,int(text.split('=')[1]));return 1
        parts=text.split();lo,hi=parts[0].split('-');self.word(a,int(lo,16));self.word(b,int(hi,16))
        sp=self.u.reg_read(UC_MIPS_REG_SP);self.u.mem_write(self.word(sp+16),parts[1].encode()+b'\0');self.u.mem_write(self.word(sp+20),parts[5].encode()+b'\0');return 4
    def c_write(self,fd,at,n):self.output+=bytes(self.u.mem_read(at,n));return n
    def c__exit(self,code):self.exit=code;self.u.emu_stop()
    def c_socket(self):return 50
    def c_mprotect(self):return 0
    def c_memset(self,at,value,n):self.u.mem_write(at,bytes([value&255])*n);return at
    def c_memcpy(self,to,source,n):self.u.mem_write(to,bytes(self.u.mem_read(source,n)));return to
    def c_poll(self,at,count,timeout):
        self.clock+=20
        while self.requests and self.requests[0][0]<=self.clock:
            self.u.mem_write(at+6,struct.pack('<H',1));return 1
        self.motor.advance(timeout);self.clock+=timeout
        if self.after and self.clock-self.began>=self.after[0]:self.level=self.after[1]
        if self.clock>=self.until:self.u.mem_write(0xa59eb8,b'\0')
        return 0
    def c_recvfrom(self,fd,at,n,flags):self.u.mem_write(at,self.requests.pop(0)[1]);return 16
    def c_sendto(self,fd,at,n,flags):self.replies.append(struct.unpack('<IIiiiiII',self.u.mem_read(at,32))[1:]);return n
    def c_open(self,path):return 60 if self.text(path)=='/dev/motor' else -1
    def c_ioctl(self,fd,code,at):
        m=self.motor
        if code==1:m.settle();m.goal=None;m.log.append(('stop',))
        elif code==3:
            dx,dy=struct.unpack('<ii',self.u.mem_read(at,8));m.settle();m.goal=(m.x+dx,m.y+dy);m.log.append(('move',dx,dy))
        elif code==4:self.u.mem_write(at,struct.pack('<iiii',int(m.x),int(m.y),int(m.goal is not None or m.foreign),m.speed))
        elif code==5:m.speed=struct.unpack('<i',self.u.mem_read(at,4))[0]
        return 0

    def start(self):
        """Run the vendor's led_and_voice_init until just after the changed place; return the threads it asks for."""
        self.started=[];self.stop=0x5aff38;self.call(0x5afe88);self.stop=None
        return self.started if self.u.reg_read(UC_MIPS_REG_PC)==0x5aff38 and self.u.reg_read(UC_MIPS_REG_SP)==self.u.reg_read(UC_MIPS_REG_FP) else None
    def install(self):self.call(self.init);return bytes(self.u.mem_read(0x5aff24,16))!=self.before
    def session(self,requests,seconds=20,home=()):
        """Run the module's thread while requests arrive at the given milliseconds."""
        start=self.began=self.clock;self.home=home
        self.requests=[(start+ms,struct.pack('<IIii',MAGIC,op,x,y)) for ms,op,x,y in requests];self.replies=[];self.motor.log=[];self.saves=0;self.notices=0
        self.until=start+seconds*1000;self.u.mem_write(0xa59eb8,b'\1')
        self.word(0xa5b0d4,self.flip);self.u.mem_write(0x1177036,struct.pack('<Iii',600,*self.place));self.u.mem_write(0xa5a900,bytes([self.app_on]))
        self.word(0xa5d298,0xffffffff)
        self.call(self.thread);return self.replies,self.motor.log


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('app');p.add_argument('module');a=p.parse_args()
    def fresh(**k):
        m=Machine(a.app,a.module,**k);return m,m.install()
    def check(name,ok,detail=''):
        print(('ok   ' if ok else 'FAIL ')+name+(' '+str(detail) if not ok else ''));check.failed|=not ok
    check.failed=False

    m,installed=fresh();check('installs in the reviewed program',installed and b'"ptz_control":"v1"' in m.output)
    for label,options in (('another program',{'executable':'/bin/busybox'}),('a second thread',{'threads':2}),
                          ('changed motor code',{'damage':0x5ad0f0}),('changed start code',{'damage':0x5aff10})):
        other,installed=fresh(**options);check('does nothing with '+label,not installed and other.exit is None and other.output==b'')

    plain=Machine(a.app,a.module);before=plain.start();after=m.start()
    check("the vendor's start goes on and adds one thread",before==[(0x5ae900,0),(0x5aeb5c,0)] and after[:2]==before and len(after)==3 and BASE<=after[2][0]<BASE+0x100000 and after[2][1]==0,(before,after))
    m.thread=after[-1][0]
    r,log=m.session([(0,STATUS,0,0)]);check('reports the position',r==[(OK,1950,375,1950,375,0,0)],r);check('status moves nothing',log==[] and m.saves==0,log)
    r,log=m.session([(0,BY,325,0)]);check('one step right',log==[('move',325,0),('stop',)] and (m.motor.x,m.motor.y)==(2275,375),log)
    check('position saved once, motion alarm muted',m.saves==1 and m.notices==1 and m.motor.speed==600,(m.saves,m.notices,m.motor.speed))
    r,log=m.session([(0,BY,0,170)]);check('one step up',log==[('move',0,170),('stop',)] and m.motor.y==545,log)
    x=m.motor.x;r,log=m.session([(0,BY,-325,0),(200,BY,-325,0),(400,BY,-325,0)]);check('quick taps add up',m.motor.x==x-975,(m.motor.x,log))
    r,log=m.session([(0,TO,3000,100)]);check('saved position, tilt first',[e[0] for e in log]==['move','move','stop'] and log[0][1]==0 and (m.motor.x,m.motor.y)==(3000,100),log)
    r,log=m.session([(0,BY,3900,0)]);check('stops at the limit',m.motor.x==3900,m.motor.x)
    r,log=m.session([(0,BY,325,0)]);check('no move beyond the limit',not [e for e in log if e[0]=='move'],log)
    r,log=m.session([(0,TO,0,0),(1500,STOP,0,0)]);check('stop holds',r[1][0]==OK and r[1][5]==0 and m.motor.goal is None and m.motor.x>0,(r,m.motor.x))
    m.motor.x,m.motor.y=1000,300;m.flip=1
    r,log=m.session([(0,BY,325,0),(3000,BY,0,170)]);check('upside-down mounting reverses both axes',(m.motor.x,m.motor.y)==(675,130) and r[0][6]==1,(m.motor.x,m.motor.y));m.flip=0
    m.motor.y=1100;r,log=m.session([(0,BY,325,0),(100,STATUS,0,0)]);check('parked lens stays parked',r[0][0]==PARKED and r[1][0]==PARKED and log==[],(r,log));m.motor.y=300
    m.motor.foreign=True;r,log=m.session([(0,BY,325,0),(100,STOP,0,0)]);check("the Eufy app's move is left alone",r[0][0]==BUSY and log==[],(r,log));m.motor.foreign=False
    m.word(0x1179088,1);r,log=m.session([(0,BY,325,0)]);check('a running tour is left alone',r[0][0]==BUSY and log==[],(r,log));m.word(0x1179088,0)
    r,log=m.session([(0,9,0,0),(50,BY,99999,0)]);check('invalid requests are refused',[e[0] for e in r]==[INVALID]*2 and log==[],r)
    off=[(0,0)];motor=m.motor;motor.x,motor.y=m.place=(1200,300)
    r,log=m.session([(9000,STATUS,0,0),(9200,BY,325,0),(9400,STOP,0,0)],home=off);check('off in Home parks the lens, and its buttons wait',log==[('move',0,800)] and [e[0] for e in r]==[PARKED]*3 and m.saves==0,(r,log,m.saves))
    motor.x,motor.y=1200,300
    r,log=m.session([(19000,STATUS,0,0)],25,[(0,0),(10000,1)]);check('on again brings it back',(motor.x,motor.y)==(1200,300) and r[-1][0]==OK and log[-1]==('stop',) and m.saves==1,(r,log,m.saves))
    r,log=m.session([(2900,TO,3000,100)],30,[(1000,0),(15000,1)]);check('a move under way when it parks is finished afterwards',(motor.x,motor.y)==(3000,100) and ('move',0,1000) in log,(motor.x,motor.y,log))
    motor.x,motor.y=0,0;r,log=m.session([],30,[(0,0),(10000,1)]);check('comes back to the saved place, not to where a start left it',(motor.x,motor.y)==(1200,300),(motor.x,motor.y,log))
    r,log=m.session([(13000,BY,0,0)],30,[(0,0),(8000,1),(9000,0),(22000,1)]);check('off, on, off and on again ends where it began',(motor.x,motor.y)==(1200,300),(motor.x,motor.y,log))
    r,log=m.session([],20,[(0,1),(4000,None),(4100,1),(6000,None),(6050,1)]);check('a file being rewritten parks nothing',log==[],log)
    m.wish=False;r,log=m.session([(9000,BY,325,0)],20,off);check('without the wish nothing parks',r[0][0]==OK and (motor.x,motor.y)==(1525,300),(r,log));m.wish=True
    motor.x,motor.y=1200,300;m.word(0x1179088,1);r,log=m.session([],10,off);check('parking waits for a running tour',log==[],log);m.word(0x1179088,0)
    m.app_on=0;r,log=m.session([],10,off);check("off in the Eufy app is left to the vendor",log==[],log);m.app_on=1
    motor.goal=None;r,log=m.session([],20,off);motor.y=500;r,log=m.session([],10,off);check('parks again after something else moved it',motor.y==1100,(motor.y,log))
    m.home=[];motor.x,motor.y=1200,300;m.word(0xb38120,50);m.u.mem_write(0x10b27df,bytes([50]))
    m.session([]);check('the microphone is left alone without a level',m.levels==[],m.levels)
    m.level='80\n';m.session([]);check('the microphone level is set once',m.levels==[80] and m.word(0xb38120)==80,m.levels)
    m.word(0xb38120,50);m.levels=[];m.session([]);check('and again after HomeKit has set its own',m.levels==[80],m.levels)
    m.levels=[];m.level='loud\n';m.session([]);m.level='900\n';m.session([]);check('an unusable level changes nothing',m.levels==[],m.levels)
    m.level='80\n';m.word(0xb38120,50);m.after=(8000,None);m.session([]);check("without the level HomeKit's own returns",m.levels==[80,50],m.levels);m.after=None
    # Three preview pictures in the vendor's queue; slot 1 is the oldest and slot 0 the newest.
    queue,slots=SCRATCH+0x4000,SCRATCH+0x4100
    def preview(asked,requests=(),waiting=0,seconds=3):
        m.u.mem_write(queue,struct.pack('<9iq',3,slots,1,1,0,3,waiting,1,1,asked)+bytes(0x48))
        for i,taken in enumerate((60000,20000,40000)):m.u.mem_write(slots+28*i,struct.pack('<iiIiiq',0x40000,9,slots,2,0,taken))
        m.word(0xb39af0,1);m.word(0xb39d18,queue);m.u.mem_write(0x12fc920,b'\5')
        m.session(list(requests),seconds);q=struct.unpack('<9i',m.u.mem_read(queue,36));return q[2:6],m.u.mem_read(0x12fc920,1)[0]
    m.level=None;q,due=preview(59000);check('Home gets the newest preview picture',q==(0,1,2,1),q);check('and no extra ones while it is not asking',due==5,due)
    q,due=preview(61000,seconds=8);check('a new picture is due soon once Home asks',due==19,due)
    q,due=preview(61000,waiting=1,seconds=8);check('but not while one is being taken',due==5,due)
    q,due=preview(59000,[(0,BY,325,0)]);check('and one is due when the lens has stopped',due==19,due)
    m.word(0xb39af0,0);m.u.mem_write(0x12fc920,b'\5');m.word(queue+20,3);m.session([(0,BY,-325,0)]);check("without Home's service nothing is touched",m.word(queue+20)==3 and m.u.mem_read(0x12fc920,1)==b'\5')
    if m.unknown:print('unsimulated calls returned 0:',' '.join(sorted(m.unknown)))
    raise SystemExit(check.failed)


if __name__=='__main__':main()
