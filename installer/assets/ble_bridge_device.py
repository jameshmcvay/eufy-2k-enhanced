# Runs on an ESP32 with MicroPython, sent there for each use by installer/ble_bridge.py and
# never stored. The counterpart of windows_helper.cs for a PC without Bluetooth Low Energy:
# the same steps, events and exit codes. The sender puts CONFIG, a JSON text, in front.
#
# The steps live here and not on the PC, so that the camera is set back even if the PC
# stops answering in between. Nothing can do that once the board has lost its power.
import bluetooth
import json
import select
import sys
import time

SERVICE = bluetooth.UUID('8c858000-0302-41c5-b46e-cf057c562025')
CHARACTERISTIC = bluetooth.UUID('8c858000-0302-4d46-bec2-ee689169f628')
SERVICE_BYTES = bytes(reversed(bytes.fromhex('8c858000030241c5b46ecf057c562025')))
SERVICE_TEXT = '8C858000-0302-41C5-B46E-CF057C562025'
SILENCE = 5  # seconds without a word from the PC


def emit(**fields):
    print(json.dumps(fields))


def packet(url):
    # Checked by the sender; it holds no character that JSON would escape.
    return ('{"msgVer":2,"opId":10,"value":"%s"}' % url).encode()


def advertised(data):
    """(name, offers the camera service) of one advertisement."""
    name, offers, at = '', False, 0
    while at + 1 < len(data) and data[at]:
        kind, value = data[at + 1], data[at + 2:at + 1 + data[at]]
        if kind in (8, 9):
            try:
                name = value.decode()
            except (UnicodeError, ValueError):
                pass
        elif kind in (6, 7):
            offers = offers or any(value[i:i + 16] == SERVICE_BYTES for i in range(0, len(value), 16))
        at += 1 + data[at]
    return name, offers


class Bridge:
    def __init__(self, config):
        self.config = config
        self.queue, self.seen, self.known = [], {}, set()
        self.phase = 'discovering'
        self.timer = None
        self.code = None
        self.connection = self.value = self.range = None
        self.characteristic = self.descriptor = None
        self.attempt = 0
        self.step = ''
        self.mtu = 23
        self.reply = b''
        self.pending = self.ready = self.sent_restore = False
        self.redirect_attempted = self.redirect_reply = self.redirect_written = False
        self.restore_reply = self.restore_written = False
        self.line = ''
        self.heard = time.ticks_ms()
        self.poller = select.poll()
        self.poller.register(sys.stdin, select.POLLIN)
        self.ble = bluetooth.BLE()
        self.ble.active(True)
        self.ble.config(mtu=256)
        self.ble.irq(self.irq)

    # The stack reuses its buffers: copy here, act in the loop.
    def irq(self, event, data):
        if event == 5:
            if len(self.queue) < 100:
                self.queue.append((event, data[0], bytes(data[1]), data[3], bytes(data[4])))
        elif event == 13:
            self.queue.append((event, data[1], data[2] == bluetooth.UUID(0x2902)))
        elif event in (18, 19):  # Notification or indication: macOS and Windows do not tell them apart.
            self.queue.append((event, bytes(data[2]), data[1]))
        elif event == 11:
            self.queue.append((event, data[1], data[2], data[3]))
        elif event in (6, 7, 8, 9, 10, 12, 14, 17, 21):
            self.queue.append((event,) + tuple(x for x in data if isinstance(x, int)))

    def arm(self, seconds, action):
        """One deadline at a time: a new one replaces the last."""
        self.timer = (time.ticks_add(time.ticks_ms(), int(seconds * 1000)), action)

    def run(self):
        if self.config['kind'] == 'scan':
            self.arm(self.config['timeout'], self.scan_ended)
            emit(event='scanning', seconds=self.config['timeout'], mode='discovery only')
        else:
            self.arm(60, lambda: self.finish('discovery_timeout', 3))
            emit(event='scanning', seconds=60)
        self.ble.gap_scan(0, 30000, 30000, True)
        while self.code is None:
            self.listen()
            while self.queue and self.code is None:
                self.handle(self.queue.pop(0))
            if self.code is None and time.ticks_diff(time.ticks_ms(), self.heard) > SILENCE * 1000:
                self.heard = time.ticks_ms()
                self.stop('host_closed')
            if self.code is None and self.timer and time.ticks_diff(time.ticks_ms(), self.timer[0]) >= 0:
                action, self.timer = self.timer[1], None
                action()
        return self.code

    def listen(self):
        wait = 20
        while self.poller.poll(wait):
            wait = 0
            c = sys.stdin.read(1)
            if not c:
                break
            if c != '\n':
                self.line = (self.line + c)[-40:]
                continue
            word, self.line = self.line.strip(), ''
            if word == 'ping':
                self.heard = time.ticks_ms()
            elif word == 'restore' and self.config.get('host_controlled'):
                self.restore('host_requested')
            elif word in ('host_closed', 'interrupted'):
                self.stop(word)
            if self.code is not None:
                return

    def stop(self, reason):
        if self.config['kind'] == 'scan':
            emit(event='interrupted', camera_contacted=False)
            self.code = 130
        elif self.phase != 'restoring':
            if self.redirect_attempted:
                self.restore(reason)
            else:
                self.finish(reason + '_before_write', 130)

    def finish(self, reason, code):
        if self.code is not None:
            return
        self.code = code
        emit(event=reason, redirect_attempted=self.redirect_attempted, redirect_reply_received=self.redirect_reply,
             restore_reply_received=self.restore_reply, restore_gatt_write_confirmed=self.restore_written,
             domain_persistence_verified=False,
             manual_restoration_required=(self.redirect_attempted or bool(self.config.get('restore_only')))
             and not (self.restore_reply and self.restore_written))

    def close(self):
        for action in (lambda: self.ble.gap_scan(None), lambda: self.ble.gap_disconnect(self.connection),
                       lambda: time.sleep_ms(300), lambda: self.ble.active(False)):
            try:
                action()
            except (OSError, TypeError, ValueError):
                pass

    # ------------------------------------------------------------ finding it

    def scan_ended(self):
        emit(event='timeout', candidates=len(self.known), probe_sent=False)
        self.code = 0

    def advertisement(self, kind, address, rssi, data):
        # Name and service can come in separate advertisements.
        if len(self.seen) > 300 and address not in self.seen:
            self.seen.clear()
        one = self.seen.setdefault(address, ['', False])
        name, offers = advertised(data)
        one[0] = name or one[0]
        one[1] = one[1] or offers
        name, offers = one
        text = '00000000-0000-0000-0000-' + ''.join('%02X' % b for b in address)
        wanted = self.config.get('expected_name')
        matches = name.lower() == (wanted or '').lower()
        if self.config['kind'] == 'scan':
            shown = matches and offers if wanted else offers or any(x in name.lower() for x in ('eufy', 'anker', 't8410'))
            if not shown or address in self.known:
                return
            self.known.add(address)
            emit(camera_candidate=text, name=name, services=[SERVICE_TEXT] if offers else [], rssi=rssi)
            if wanted:
                emit(event='selected_camera_discovered', camera_contacted=False)
                self.code = 0
            return
        target = self.config.get('address')
        if self.step or not name or (target and text != target):
            return
        if not matches:
            if target:
                self.finish('advertisement_identity_mismatch', 4)
            return
        if not target and not offers:
            return
        emit(event='camera_selected', uuid=text, name=name)
        self.peer = kind, address
        self.ble.gap_scan(None)
        self.connect()

    # ------------------------------------------------------------ connecting

    def connect(self):
        """Nothing is written before begin(), so a first connection that fails is simply tried again."""
        self.attempt += 1
        self.step = 'connect'
        self.connection = self.range = self.characteristic = self.descriptor = None
        if self.attempt > 3:
            self.finish('connection_failed', 4)
            return
        try:
            self.ble.gap_connect(self.peer[0], self.peer[1], 8000)
        except OSError:
            time.sleep_ms(500)
            self.queue.append((8, 65535))

    def begin_step(self, step, call, *args):
        self.step = step
        try:
            call(self.connection, *args)
            return True
        except OSError:
            return False

    def retry(self):
        try:
            self.ble.gap_disconnect(self.connection)  # Its event starts the next attempt.
        except (OSError, TypeError):
            self.queue.append((8, 65535))

    def handle(self, item):
        event = item[0]
        if event == 5:
            if self.phase == 'discovering':
                self.advertisement(*item[1:])
        elif event == 7 and self.step == 'connect':
            self.connection = item[1]
            if not self.begin_step('mtu', self.ble.gattc_exchange_mtu):
                self.services()
        elif event == 8:
            if self.phase != 'discovering':
                self.finish('disconnected', 7)
            elif self.step:
                self.connect()
        elif event in (18, 19):
            emit(event='camera_message', kind='notification' if event == 18 else 'indication', own=item[2] == self.value,
                 bytes=len(item[1]), start=''.join(chr(b) if 32 <= b < 127 else '.' for b in item[1][:200]))
            self.received(item[1])
        elif event == 21:
            self.mtu = item[2]
            if self.step == 'mtu':
                self.services()
        elif event == 9 and self.step == 'services':
            self.range = item[2], item[3]
        elif event == 10 and self.step == 'services':
            if item[2]:
                self.retry()
            elif not self.range:
                self.finish('service_missing', 4)
            elif not self.begin_step('characteristics', self.ble.gattc_discover_characteristics, self.range[0], self.range[1], CHARACTERISTIC):
                self.retry()
        elif event == 11 and self.step == 'characteristics':
            self.characteristic = item[1:]
        elif event == 12 and self.step == 'characteristics':
            if item[2]:
                self.retry()
            elif not self.characteristic or self.characteristic[2] & 24 != 24:  # write, notify
                self.finish('characteristic_missing', 4)
            else:
                self.value = self.characteristic[1]
                if not self.begin_step('descriptors', self.ble.gattc_discover_descriptors, self.value, self.characteristic[0]):
                    self.subscribed(266)
        elif event == 13 and self.step == 'descriptors':
            if item[2]:
                self.descriptor = item[1]
        elif event == 14 and self.step == 'descriptors':
            if self.descriptor is None:
                self.subscribed(266)
            elif not self.begin_step('subscribe', self.ble.gattc_write, self.descriptor, b'\x01\x00', 1):
                self.retry()
        elif event == 17:
            if self.step == 'subscribe':
                self.subscribed(item[3])
            elif self.pending and item[2] == self.value:
                self.written(item[3] == 0)

    def services(self):
        if not self.begin_step('services', self.ble.gattc_discover_services, SERVICE):
            self.retry()

    def subscribed(self, status):
        if status:
            # 256 and up are the camera's own answers.
            emit(event='notification_subscription_failed', domain='att' if status >= 256 else 'stack', code=status % 256)
            # Only the quirk already seen on this camera is accepted: it has no descriptor to write to.
            if status != 266:
                self.finish('notification_error', 4)
                return
        self.begin()

    # ------------------------------------------------------------ the exchange

    def begin(self):
        self.step = 'exchange'
        emit(event='connection_details', mtu=self.mtu, properties=self.characteristic[2], descriptor=self.descriptor is not None)
        urls = [self.config['restore_url']] + ([self.config['temporary_url']] if self.config.get('temporary_url') else [])
        # A longer write would be cut off silently. Check BOTH before the first persistent one.
        if any(len(packet(url)) > self.mtu - 3 for url in urls):
            self.finish('message_exceeds_maximum_write', 4)
            return
        if self.config.get('restore_only'):
            self.restore('restore_only')
            return
        self.phase = 'redirecting'
        self.redirect_attempted = True
        self.arm(8, lambda: self.restore('redirect_reply_timeout'))
        self.send(self.config['temporary_url'])

    def restore(self, reason):
        if self.phase == 'restoring' or self.code is not None:
            return
        if self.step != 'exchange':
            self.finish('connection_lost', 7)
            return
        # This phase prevents another redirect even after errors or interrupts.
        self.phase = 'restoring'
        emit(event='restoration_started', reason=reason)
        self.arm(10, lambda: self.finish('restoration_timeout', 7))
        # Wait for an outstanding write to avoid misattributing its result.
        if not self.pending:
            self.send(self.config['restore_url'])

    def send(self, url):
        data = packet(url)
        self.reply = b''
        self.pending = True
        if self.phase == 'restoring':
            self.sent_restore = True
        emit(event='domain_write_requested', value=url, bytes=len(data))
        try:
            self.ble.gattc_write(self.connection, self.value, data, 1)
        except OSError:
            self.queue.append((17, self.connection, self.value, 1))

    def written(self, ok):
        self.pending = False
        if self.phase == 'restoring' and not self.sent_restore:
            self.send(self.config['restore_url'])
        elif not ok:
            if self.phase == 'restoring':
                self.finish('restore_write_failed', 7)
            else:
                self.restore('redirect_write_failed')
        elif self.phase == 'restoring':
            self.restore_written = True
            self.complete()
        else:
            self.redirect_written = True
            emit(event='redirect_gatt_write_confirmed')
            self.redirected()

    def received(self, data):
        self.reply = (self.reply + data).rstrip(b'\x00')
        if len(self.reply) > 1024:
            self.reply = b''
        try:
            answer = json.loads(self.reply)
        except (ValueError, UnicodeError):
            return
        if not isinstance(answer, dict):
            return
        self.reply = b''
        if answer.get('opId') != 11:
            return
        if self.phase == 'redirecting':
            self.redirect_reply = True
            self.redirected()
        elif self.phase == 'restoring' and self.sent_restore:
            self.restore_reply = True
            self.complete()

    def redirected(self):
        if self.phase != 'redirecting' or not (self.redirect_reply and self.redirect_written):
            return
        if self.config.get('leave_redirected'):
            self.finish('left_redirected_restore_after_reboot_test', 0)
            return
        self.phase = 'holding'
        emit(event='redirect_ready', redirect_reply_received=True, redirect_gatt_write_confirmed=True, automatic_restore_seconds=100)
        self.arm(100, lambda: self.restore('host_deadline'))

    def complete(self):
        if self.restore_reply and self.restore_written:
            self.finish('restore_exchange_completed_verify_network', 0)


def main():
    try:
        import micropython
        micropython.kbd_intr(-1)  # A stray Ctrl+C must not stop a restoration.
    except ImportError:
        micropython = None
    bridge = None
    code = 4
    try:
        bridge = Bridge(json.loads(CONFIG))
        code = bridge.run()
    finally:
        if bridge:
            bridge.close()
        if micropython:
            micropython.kbd_intr(3)
        emit(exit=code)


main()
