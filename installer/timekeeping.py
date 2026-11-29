"""Local-only time-source settings and read-only diagnostics, without DNS."""
import ipaddress
import json
import math
from common import Stop, require

PRIVATE=tuple(ipaddress.ip_network(n) for n in ('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16'))
HELPER='/system/streaming-v1/time-probe'


def validate_options(action,server,seconds,apply=False):
    require(action in ('status','probe','configure','disable'),'Unknown clock action.')
    require(not apply or action in ('configure','disable'),'--apply is only valid for configure or disable.')
    if action in ('status','disable'):
        require(server is None and seconds==5,'Server and deadline options require clock probe or configure.')
        return
    require(isinstance(server,str),'Specify a private LAN NTP server with --server IP.')
    try:address=ipaddress.IPv4Address(server)
    except ipaddress.AddressValueError:raise Stop('The time server must be a literal private IPv4 address; DNS is not used.') from None
    require(any(address in subnet for subnet in PRIVATE),'The time server must be on a private LAN; public, multicast and loopback addresses are refused.')
    require(type(seconds) is int and 1<=seconds<=30,'The NTP probe deadline must be 1..30 seconds.')


def probe(target,server,seconds,ssh):
    validate_options('probe',server,seconds)
    # Numeric arguments were validated above. The helper is foreground-only,
    # and its own monotonic deadline survives loss of the SSH connection.
    raw=ssh(target,f'if test -x {HELPER}; then {HELPER} {server} {seconds} || :; else echo missing-time-probe; fi',timeout=seconds+10)
    require(raw.strip()!='missing-time-probe','This firmware does not include the local time probe. Install the matching candidate before using clock probe.')
    require(len(raw)<=4096,'Unexpected time-probe output.')
    try:result=json.loads(raw)
    except ValueError:raise Stop('Invalid time-probe response; no synchronization is claimed.') from None
    require(isinstance(result,dict) and result.get('schema')==1 and result.get('clock_changed') is False and
            type(result.get('valid_reply')) is bool,'Invalid time-probe response.')
    if result['valid_reply']:
        require(result.get('source_authenticated') is False and type(result.get('stratum')) is int and 1<=result['stratum']<=15,
                'Invalid time-server metadata.')
        for field in ('offset_seconds','round_trip_seconds','uncertainty_seconds','server_epoch_seconds'):
            require(type(result.get(field)) in (int,float) and math.isfinite(result[field]),'Invalid time measurement.')
        require(0<=result['round_trip_seconds']<=30 and 0<=result['uncertainty_seconds']<=17 and
                946684800<=result['server_epoch_seconds']<4102444800,'Invalid time measurement bounds.')
        result={k:result[k] for k in ('schema','valid_reply','clock_changed','source_authenticated','stratum',
                                    'offset_seconds','round_trip_seconds','uncertainty_seconds','server_epoch_seconds')}
    else:
        # Only fixed diagnostic labels can reach normal output, never raw logs.
        errors={'private_ipv4_required','timeout_must_be_1_to_30_seconds','random_source_unavailable',
                'socket_failed','nonblocking_failed','connect_failed','clock_read_failed','send_failed',
                'monotonic_clock_changed','poll_failed','receive_failed','no_valid_reply','timeout'}
        require(result.get('error') in errors,'Unrecognized time-probe error.')
        result={k:result[k] for k in ('schema','valid_reply','clock_changed','error')}
    return {**result,'server':server,'query_origin':'camera','camera_settings_changed':False,
            'synchronization_enabled':False,'cold_boot_timekeeping_verified':False}


def configure(target,action,server,seconds,apply,ssh):
    validate_options(action,server,seconds,apply)
    require(action in ('configure','disable'),'Unknown clock setting action.')
    plan={'action':action,'server':server if action=='configure' else None,
          'camera_settings_changed':apply,'clock_changed_by_this_command':False,
          'effective':'after next normal boot; only during local-only isolation' if action=='configure' else 'existing service stops when it observes the removed setting',
          'internet_fallback':False,'cold_boot_timekeeping_verified':False}
    if not apply:return plan
    version=ssh(target,'cat /system/streaming-v1/clock-version 2>/dev/null || :').strip()
    require(version=='1','Install the matching local-timekeeping candidate before changing this setting.')
    if action=='configure':
        evidence=probe(target,server,seconds,ssh)
        require(evidence['valid_reply'] and evidence['uncertainty_seconds']<=.25,
                'The camera could not validate this LAN time source with sufficient precision. No setting changed.')
    directory='/data/eufy-control'
    path=directory+'/time-server'
    command=f'set -e; umask 077; test ! -L {directory}; mkdir -p {directory}; chmod 700 {directory}; test ! -L {path}; '
    if action=='configure':
        # server is a validated IPv4 literal, never arbitrary configuration text.
        command+=f'test ! -L {path}.new; printf "%s\\n" {server} > {path}.new; sync; mv {path}.new {path}; sync; cat {path}'
        require(ssh(target,command).strip()==server,'Time-source readback differs; inspect clock status before retrying.')
    else:
        ssh(target,command+f'rm -f {path}; sync; test ! -e {path}')
    return plan


def service_status(values,epoch):
    server=values.get('clock_server','').strip()
    if server:validate_options('configure',server,5)
    states={'absent','waiting-for-isolation','competing-time-service','invalid-uptime',
            'initial-correction','initial-correction-complete','initial-correction-failed',
            'tracking','clock-service-failed','disabled-or-configuration-changed','stopped'}
    state=values.get('clock_state','absent')
    require(state in states,'Unrecognized clock service state.')
    result={'available':values.get('clock_version')=='1','configured_server':server or None,
            'service_state':state,'daemon_reports_synchronized':False,
            'source_authenticated':False}
    row=values.get('clock_tracking','').strip().split(',')
    # Bounded initial acquisition now uses the normal daemon too. Report its
    # actual source evidence without presenting the phase name as success.
    if state not in ('tracking','initial-correction') or len(row)!=14 or not server or values.get('clock_runtime_server')!=server:return result
    try:
        stratum=int(row[2]);reference=float(row[3]);correction=float(row[4]);interval=float(row[12])
        rootdelay=float(row[10]);dispersion=float(row[11])
    except ValueError:return result
    if not all(math.isfinite(n) for n in (reference,correction,interval,rootdelay,dispersion)):return result
    age=epoch-reference
    # The camera's date command reports whole seconds, unlike the reference.
    recent=-1<=age<=max(180,min(600,interval*3))
    synchronized=row[1]==server and 1<=stratum<=15 and row[13] in ('Normal','Insert second','Delete second') and recent
    root_distance=max(0,rootdelay)/2+max(0,dispersion)
    estimated_error_bound=abs(correction)+root_distance
    result.update(daemon_reports_synchronized=synchronized,stratum=stratum,
                  reference_age_seconds=round(age,3),remaining_correction_seconds=correction,
                  within_half_second_of_source_estimate=synchronized and estimated_error_bound<=.5,
                  root_distance_seconds=root_distance,
                  estimated_error_bound_seconds=estimated_error_bound)
    return result
