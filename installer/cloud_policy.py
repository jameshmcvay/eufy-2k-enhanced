"""Owner-selectable local answers for the vendor cloud host names."""
import re
import shutil
from common import HERE, require

DOMAINS=('eufylife.com','anker-in.com')
HOSTS=('security-app.eufylife.com','security-app-eu.eufylife.com','security-app-ci.eufylife.com',
       'security-app-qa.eufylife.com','security-app-short-qa.eufylife.com','security-app-eu-qa.eufylife.com',
       'security-app-cn-qa.anker-in.com','pushproxy-sqa.eufylife.com','pushproxy-eu-qa.eufylife.com',
       'p2p-vir-2.eufylife.com','p2p-vir-3.eufylife.com','p2p-vir-6.eufylife.com','p2p-vir-8.eufylife.com',
       'p2p-vir-cn-qa.anker-in.com','webrtc-signal-eu-qa.eufylife.com')
PROGRAMS=('bin/home_security','bin/webrtc_client')


def names(blob):
    pattern=rb'(?<![A-Za-z0-9.-])((?:[a-z0-9-]+\.)+(?:'+'|'.join(re.escape(d) for d in DOMAINS).encode()+rb'))(?![A-Za-z0-9.-])'
    return {m.decode() for m in re.findall(pattern,blob)}


def hosts_file():
    return ''.join('127.0.0.1\t'+name+'\n' for name in HOSTS)


def install(tree,package):
    found=set()
    for program in PROGRAMS:found|=names((tree/program).read_bytes())
    require(found==set(HOSTS),'Vendor cloud host names differ from the reviewed list.')
    (package/'cloud-hosts').write_text(hosts_file());(package/'cloud-hosts').chmod(0o644)
    shutil.copyfile(HERE/'assets/owner_cloud.sh',package/'cloud.sh');(package/'cloud.sh').chmod(0o755)
    (package/'cloud-version').write_text('1\n');(package/'cloud-version').chmod(0o644)


def boot_hook(body):
    start='/system/bin/home_security &'
    require(body.count(start)==1,'Unexpected vendor startup script.')
    # Before the vendor service: its first requests are made during startup.
    return body.replace(start,'/system/streaming-v1/cloud.sh >> /tmp/eufy-cloud-policy.log 2>&1 || :\n'+start)
