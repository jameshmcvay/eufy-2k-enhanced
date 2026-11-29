"""Pinned minimal Chrony build for local-only timekeeping; no network here."""
import os
import shlex
import shutil
import tarfile
from common import require,run,sha

ARCHIVE='chrony-4.9.tar.gz'
URL='https://chrony-project.org/releases/'+ARCHIVE
SIZE=663809
SHA256='4924c6f530105bcd5b9e9e33c48a2ae1bfd889222c8480bc41601110efc864d0'
OPTIONS=(
    '--host-system=Linux','--host-release=3.10.14','--host-machine=mips',
    '--disable-readline','--disable-sechash','--disable-nts','--disable-refclock',
    '--disable-ipv6','--disable-rtc','--disable-privdrop','--disable-timestamping',
    '--without-seccomp','--with-ntp-era=1577836800',
    '--with-pidfile=/tmp/eufy-clock/chronyd.pid','--chronyrundir=/tmp/eufy-clock',
    '--chronyvardir=/tmp/eufy-clock','--sysconfdir=/tmp/eufy-clock',
)


def build(cache,out,package,zig):
    archive=cache/ARCHIVE
    require(archive.stat().st_size==SIZE and sha(archive)==SHA256,'Chrony source checksum mismatch; run prepare.')
    with tarfile.open(archive) as source:source.extractall(out,filter='data')
    source=out/'chrony-4.9'
    cc=source/'eufy-cc'
    cc.write_text('#!/bin/sh\nexec '+shlex.quote(str(zig))+' cc -target mipsel-linux.3.10-musleabi -mcpu=mips32r2 -msoft-float "$@"\n')
    cc.chmod(0o700)
    env=dict(os.environ,CC=shlex.quote(str(cc)),CFLAGS='-Oz -flto',
             LDFLAGS='-static -flto -Wl,--build-id=none -s',PKG_CONFIG='/usr/bin/false',
             SOURCE_DATE_EPOCH='1784813578')
    run(['./configure',*OPTIONS],cwd=source,env=env)
    run(['make','-j4','chronyd','chronyc'],cwd=source,env=env,timeout=300)
    for name in ('chronyd','chronyc'):
        shutil.copyfile(source/name,package/name);(package/name).chmod(0o755)
    shutil.copyfile(source/'COPYING',package/'CHRONY-COPYING');(package/'CHRONY-COPYING').chmod(0o644)
    (package/'clock-version').write_text('1\n');(package/'clock-version').chmod(0o644)
