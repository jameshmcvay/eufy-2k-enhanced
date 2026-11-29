"""Bounded RTSP metadata readiness; never opens a media session or logs secrets."""
import base64
import hashlib
import re
import secrets
import socket
import time
from urllib.request import parse_http_list, parse_keqv_list
from common import Stop, ipv4, require


class ReadinessError(Stop):
    def __init__(self, message, evidence):
        super().__init__(message)
        self.evidence = evidence


class ProtocolError(Exception):
    pass


def remaining(deadline):
    value = deadline - time.monotonic()
    if value <= 0:
        raise TimeoutError
    return value


def exchange(sock, uri, sequence, authorization, deadline):
    request = f'DESCRIBE {uri} RTSP/1.0\r\nCSeq: {sequence}\r\nAccept: application/sdp\r\n'
    if authorization:
        request += 'Authorization: ' + authorization + '\r\n'
    sock.settimeout(remaining(deadline))
    sock.sendall((request + '\r\n').encode())
    data = b''
    while b'\r\n\r\n' not in data:
        sock.settimeout(remaining(deadline))
        chunk = sock.recv(4096)
        if not chunk:
            raise ConnectionResetError
        data += chunk
        if len(data) > 16384:
            raise ProtocolError('invalid-response')
    head, body = data.split(b'\r\n\r\n', 1)
    try:
        lines = head.decode('ascii').split('\r\n')
        match = re.fullmatch(r'RTSP/1\.0 ([1-5][0-9]{2}) [\x20-\x7e]*', lines[0])
        if not match:
            raise ValueError
        headers = {}
        for line in lines[1:]:
            name, value = line.split(':', 1)
            name = name.lower()
            if not re.fullmatch(r'[a-z0-9-]+', name) or name in headers:
                raise ValueError
            if any(ord(c) < 32 or ord(c) > 126 for c in value):
                raise ValueError
            headers[name] = value.strip()
        length = headers.get('content-length', '0')
        if not re.fullmatch(r'[0-9]{1,6}', length) or int(length) > 65536:
            raise ValueError
        length = int(length)
        if len(body) > length or 'transfer-encoding' in headers:
            raise ValueError
    except (ValueError, UnicodeError):
        raise ProtocolError('invalid-response') from None
    # Consume the bounded SDP/challenge body without storing it in evidence.
    while len(body) < length:
        sock.settimeout(remaining(deadline))
        chunk = sock.recv(length - len(body))
        if not chunk:
            raise ConnectionResetError
        body += chunk
    return int(match[1]), headers


def authorization(challenge, username, password, uri):
    try:
        scheme, values = challenge.split(' ', 1)
        if scheme.lower() == 'basic':
            return 'Basic ' + base64.b64encode((username + ':' + password).encode()).decode()
        if scheme.lower() != 'digest':
            raise ValueError
        pieces = parse_http_list(values)
        names = [v.split('=', 1)[0].strip().lower() for v in pieces]
        if len(set(names)) != len(names):
            raise ValueError
        params = {k.lower(): v for k, v in parse_keqv_list(pieces).items()}
        realm, nonce = params['realm'], params['nonce']
        algorithm = params.get('algorithm', 'MD5').lower()
        if not realm or not nonce or algorithm not in ('md5', 'md5-sess'):
            raise ValueError
        qop = params.get('qop')
        if qop is not None and 'auth' not in [v.strip() for v in qop.split(',')]:
            raise ValueError
        md5 = lambda value: hashlib.md5(value.encode()).hexdigest()
        quote = lambda value: '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'
        cnonce = secrets.token_hex(16)
        ha1 = md5(username + ':' + realm + ':' + password)
        if algorithm == 'md5-sess':
            ha1 = md5(ha1 + ':' + nonce + ':' + cnonce)
        ha2 = md5('DESCRIBE:' + uri)
        response = md5(ha1 + ':' + nonce + (':00000001:' + cnonce + ':auth' if qop else '') + ':' + ha2)
        fields = [('username', username), ('realm', realm), ('nonce', nonce), ('uri', uri), ('response', response)]
        if 'opaque' in params:
            fields.append(('opaque', params['opaque']))
        if qop or algorithm == 'md5-sess':
            fields.append(('cnonce', cnonce))
        result = 'Digest ' + ', '.join(k + '=' + quote(v) for k, v in fields)
        if 'algorithm' in params:
            result += ', algorithm=' + ('MD5-sess' if algorithm == 'md5-sess' else 'MD5')
        if qop:
            result += ', qop=auth, nc=00000001'
        return result
    except (ValueError, KeyError, TypeError):
        raise ProtocolError('unsupported-authentication') from None


def probe(host, username, password, timeout):
    deadline = time.monotonic() + timeout
    uri = f'rtsp://{host}:554/live0'
    row = {}
    try:
        with socket.create_connection((host, 554), timeout=remaining(deadline)) as sock:
            status, headers = exchange(sock, uri, 1, None, deadline)
            row['unauthenticated_status'] = status
            if status == 401 and username is not None:
                auth = authorization(headers.get('www-authenticate', ''), username, password, uri)
                status, _ = exchange(sock, uri, 2, auth, deadline)
                row['authenticated_status'] = status
            if status == 200:
                row['outcome'] = 'ready' if username is None or row.get('authenticated_status') == 200 else 'authentication-not-enforced'
            elif status in (401, 403):
                row['outcome'] = 'authentication-rejected'
            elif status in (404, 503):
                row['outcome'] = 'starting'
            else:
                row['outcome'] = 'unexpected-status'
    except ProtocolError as e:
        row['outcome'] = str(e)  # Only the two fixed internal labels above.
    except OSError:
        row['outcome'] = 'connection-unavailable'
    return row


def wait_ready(host, username=None, password=None, *, seconds=180):
    host = ipv4(host)
    require(type(seconds) is int and 1 <= seconds <= 180, 'RTSP startup deadline must be 1..180 seconds.')
    require((username is None and password is None) or
            (isinstance(username, str) and isinstance(password, str) and 0 < len(username) <= 256 and
             0 < len(password) <= 1024 and ':' not in username and
             all(ord(c) >= 32 and ord(c) != 127 for c in username + password)), 'Invalid saved RTSP credentials.')
    started = time.monotonic()
    deadline = started + seconds
    evidence = {'ready': False, 'scope': 'DESCRIBE metadata only; no SETUP, PLAY or media', 'attempts': []}
    while time.monotonic() < deadline:
        budget = deadline - time.monotonic()
        if budget <= 0:
            break
        row = probe(host, username, password, min(5, budget))
        row['elapsed_seconds'] = round(time.monotonic() - started, 3)
        evidence['attempts'].append(row)
        if row['outcome'] == 'ready':
            evidence['ready'] = True
            return evidence
        if row['outcome'] not in ('starting', 'connection-unavailable'):
            messages = {
                'authentication-rejected': 'The camera rejected its saved RTSP credentials. Check its RTSP settings before retrying.',
                'authentication-not-enforced': 'RTSP authentication is configured, but the camera accepted an unauthenticated request. Check its RTSP settings before retrying.',
                'unsupported-authentication': 'The camera offered an unsupported RTSP authentication method. No settings were changed.',
                'invalid-response': 'The camera returned an invalid RTSP response. No settings were changed.',
                'unexpected-status': 'The camera refused the RTSP startup check. Inspect the saved readiness result before retrying.',
            }
            raise ReadinessError(messages[row['outcome']], evidence)
        time.sleep(min(3, max(0, deadline - time.monotonic())))
    raise ReadinessError(f'RTSP did not become ready within {seconds} seconds. Leave the camera powered on and resume this installation.', evidence)
