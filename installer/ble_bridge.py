#!/usr/bin/env python3
"""Bluetooth for a PC that has no Bluetooth Low Energy: an ESP32 with MicroPython on USB.

Takes the place of eufy-helper.exe: same options, JSON lines and exit codes. Closing
stdin or Ctrl+C asks for restoration. The program for the board is sent each time and
kept in its memory only; see assets/ble_bridge_device.py.
"""
import argparse
import json
import os
import re
import select
import signal
import sys
import termios
import time
import tty
import uuid
from pathlib import Path
from common import HERE, Stop, require

PROGRAM = HERE / 'assets/ble_bridge_device.py'
LOG = Path.home() / '.local/state/eufy-installer/bluetooth-board.log'
ORIGINALS = ('https://security-app-eu.eufylife.com', 'https://security-app.eufylife.com')


class Board:
    """MicroPython's raw mode over a serial port."""

    def __init__(self, port):
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            tty.setraw(self.fd)
        except termios.error:
            pass  # Such a USB port often reports 0 baud, which MSYS2 refuses. It has no line to set up anyway.
        self.data = b''

    def close(self):
        os.close(self.fd)

    def fill(self, seconds):
        """Read what has arrived, waiting up to this long for something."""
        if not select.select([self.fd], [], [], max(0, seconds))[0]:
            return False
        try:
            data = os.read(self.fd, 4096)
        except BlockingIOError:
            return False
        if not data:
            raise OSError('serial port closed')
        self.data += data
        return True

    def write(self, data):
        deadline = time.monotonic() + 5
        while data:
            if not select.select([], [self.fd], [], 1)[1] and time.monotonic() > deadline:
                raise OSError('serial port does not accept data')
            try:
                data = data[os.write(self.fd, data[:256]):]
            except BlockingIOError:
                time.sleep(.01)

    def until(self, text, seconds):
        deadline = time.monotonic() + seconds
        while text not in self.data:
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            self.fill(left)
        before, self.data = self.data.split(text, 1)
        return before

    def take(self, count, seconds=3):
        deadline = time.monotonic() + seconds
        while len(self.data) < count:
            require(time.monotonic() < deadline, 'The Bluetooth board stopped answering.')
            self.fill(deadline - time.monotonic())
        taken, self.data = self.data[:count], self.data[count:]
        return taken

    def open_raw(self, seconds):
        """Raw mode with nothing left over from before. A restoration still running there is waited for."""
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            self.write(b'\r\x03\x03\x01')
            if self.until(b'raw REPL; CTRL-B to exit\r\n>', 1) is None:
                continue
            self.write(b'\x04')
            if self.until(b'soft reboot\r\n', 3) is not None and self.until(b'raw REPL; CTRL-B to exit\r\n>', 5) is not None:
                return True
        return False

    def start(self, code):
        """Send a program with flow control and start it. Its output follows in self.data."""
        self.data = b''
        self.write(b'\x05A\x01')
        require(self.take(2) == b'R\x01', 'The MicroPython on the Bluetooth board is too old. Install the current one.')
        window = int.from_bytes(self.take(2), 'little')
        room = window
        while code:
            while room == 0 or self.data:
                signal_byte = self.take(1)
                require(signal_byte == b'\x01', 'The Bluetooth board refused the program.')
                room += window
            part, code = code[:room], code[room:]
            room -= len(part)
            self.write(part)
            self.fill(0)
        self.write(b'\x04')
        require(self.until(b'\x04', 5) is not None, 'The Bluetooth board did not take the program.')

    def ask(self, code):
        self.start(code.encode())
        output = self.until(b'\x04', 5)
        require(output is not None and self.until(b'\x04', 5) == b'' and self.until(b'>', 5) == b'', 'The Bluetooth board did not answer as expected.')
        return output.decode().strip()


def describe(port):
    """What is on this port, or None if it is not a MicroPython board with Bluetooth."""
    try:
        board = Board(port)
    except (OSError, termios.error):
        return None
    try:
        if not board.open_raw(4):
            return None
        return board.ask('import bluetooth,os\nprint(os.uname().machine)') or None
    except (OSError, Stop, UnicodeDecodeError):
        return None
    finally:
        board.close()


def emit(**fields):
    try:
        # The session keeps only the outcome. What the camera said is needed to find out why one failed.
        LOG.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        fresh = LOG.exists() and LOG.stat().st_size > 200000
        with open(LOG, 'w' if fresh else 'a', opener=lambda name, flags: os.open(name, flags, 0o600)) as log:
            log.write(time.strftime('%F %T ') + json.dumps(fields, sort_keys=True) + '\n')
    except OSError:
        pass
    try:
        print(json.dumps(fields, sort_keys=True), flush=True)
    except OSError:
        pass  # A closed pipe must not stop a restoration that is under way.


def options(arguments):
    p = argparse.ArgumentParser()
    p.add_argument('port')
    p.add_argument('kind', choices=['scan', 'domain'])
    p.add_argument('--expected-name')
    p.add_argument('--timeout', type=int, default=30)
    p.add_argument('--address', type=uuid.UUID)
    p.add_argument('--restore-url')
    p.add_argument('--temporary-url')
    for name in ('execute', 'restore-only', 'leave-redirected', 'host-controlled'):
        p.add_argument('--' + name, action='store_true')
    a = p.parse_args(arguments)
    require(a.expected_name is None or re.fullmatch(r'Cam_[0-9a-fA-F]{4}', a.expected_name), 'Expected exact Cam_xxxx advertisement name')
    if a.kind == 'scan':
        require(1 <= a.timeout <= 60, 'Expected 1..60 seconds')
        return a
    require(a.expected_name and a.execute, 'A name and --execute are required')
    require(a.restore_url in ORIGINALS, 'Explicit supported original cloud URL required')
    require(a.restore_only != bool(a.temporary_url), 'Choose temporary URL or restore-only')
    require(a.restore_only or a.leave_redirected != a.host_controlled, 'Choose leave-redirected or host-controlled')
    require(not a.restore_only or not (a.leave_redirected or a.host_controlled), 'Restore-only stands alone')
    if a.temporary_url:
        found = re.fullmatch(r'http://(\d{1,3}(?:\.\d{1,3}){3}):(\d{4,5})', a.temporary_url)
        from ipaddress import IPv4Address, IPv4Network
        try:
            private = found and any(IPv4Address(found[1]) in IPv4Network(n) for n in ('10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16'))
        except ValueError:
            private = False
        require(private and 1024 <= int(found[2]) <= 65535, 'Temporary URL must be http://RFC1918_IPV4:PORT')
    return a


def relay(board, code):
    """Pass events out and requests in until the program ends. Returns its exit code."""
    wanted = []
    for number in (signal.SIGINT, signal.SIGTERM):
        signal.signal(number, lambda *_: wanted.append(b'interrupted\n'))
    board.start(code)
    listening, typed, next_word, stopped = True, b'', 0, None
    while True:
        if time.monotonic() >= next_word:
            board.write(b'ping\n')
            next_word = time.monotonic() + 1
        while wanted:
            board.write(wanted.pop(0))
            stopped = stopped or time.monotonic()
        if stopped and time.monotonic() - stopped > 30:
            raise OSError('no result')
        ready = select.select([board.fd] + ([0] if listening else []), [], [], .2)[0]
        if 0 in ready:
            text = os.read(0, 4096)
            typed += text
            if not text:
                listening = False
                wanted.append(b'host_closed\n')
            while b'\n' in typed:
                line, typed = typed.split(b'\n', 1)
                if line.strip() == b'restore':
                    board.write(b'restore\n')
        if board.fd in ready:
            board.fill(0)
        while b'\n' in board.data:
            line, board.data = board.data.split(b'\n', 1)
            try:
                row = json.loads(line.strip(b'\x04\r '))
            except ValueError:
                continue
            if not isinstance(row, dict):
                continue
            if set(row) == {'exit'}:
                # Let it end by itself: closing the port at once could cut that short.
                board.until(b'\x04>', 3)
                return row['exit']
            if row.get('event') == 'domain_write_requested':
                relay.wrote = True
            emit(**row)
        if board.data.endswith(b'\x04>'):
            raise OSError('the program on the board ended early')


relay.wrote = False


def main():
    try:
        a = options(sys.argv[1:])
    except Stop as error:
        emit(error=str(error))
        return 2
    config = {key: str(value).upper() if key == 'address' else value for key, value in vars(a).items() if value not in (None, False) and key != 'port'}
    code = 'CONFIG = ' + repr(json.dumps(config)) + '\n' + PROGRAM.read_text(encoding='utf-8')
    try:
        board = Board(a.port)
        require(board.open_raw(40), 'The Bluetooth board does not answer.')
        return relay(board, code.encode())
    except (OSError, Stop, termios.error) as error:
        # The board sets the camera back by itself if it still can, but nobody here sees it.
        emit(event='bridge_lost', detail=str(error), redirect_attempted=relay.wrote and not a.restore_only,
             redirect_reply_received=False, restore_reply_received=False, restore_gatt_write_confirmed=False,
             domain_persistence_verified=False, manual_restoration_required=relay.wrote or a.restore_only)
        return 7


if __name__ == '__main__':
    sys.exit(main())
