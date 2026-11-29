// T8410 2.3.2.4 connectivity experiment. Defaults to an offline plan.
// --execute performs persistent writes; the second write requests restoration.
// A BLE reply is not proof of persistence. Verify both endpoints with captures.
import Foundation
import CoreBluetooth
import Darwin

let serviceID = CBUUID(string: "8c858000-0302-41c5-b46e-cf057c562025")
let characteristicID = CBUUID(string: "8c858000-0302-4d46-bec2-ee689169f628")
var restoreURL = ""
var expectedName = ""
var target: UUID?
var temporaryURL: String?
var execute = false
var restoreOnly = false
var leaveRedirected = false
var hostControlled = false
var hold: Double = 20

func emit(_ value: [String: Any]) {
    var event = value
    event["time_utc"] = ISO8601DateFormatter().string(from: Date())
    let data = try! JSONSerialization.data(withJSONObject: event, options: [.sortedKeys])
    print(String(data: data, encoding: .utf8)!)
    fflush(stdout)
}
func fail(_ text: String) -> Never { emit(["error": text]); exit(2) }
func packet(_ value: String) -> Data {
    return try! JSONSerialization.data(withJSONObject: ["opId": 10, "msgVer": 2, "value": value], options: [.sortedKeys, .withoutEscapingSlashes])
}
func validateLocalURL(_ value: String) -> Bool {
    guard let u = URLComponents(string: value), u.scheme == "http", let host = u.host,
          let port = u.port, (1024...65535).contains(port), u.user == nil, u.password == nil,
          u.path.isEmpty, u.query == nil, u.fragment == nil,
          value == "http://\(host):\(port)" else { return false }
    let parts = host.split(separator: ".", omittingEmptySubsequences: false)
    let octets = parts.compactMap { UInt8($0) }
    guard octets.count == 4, parts.count == 4,
          zip(parts, octets).allSatisfy({ String($0.0) == String($0.1) }) else { return false }
    return octets[0] == 10 || (octets[0] == 172 && (16...31).contains(octets[1])) || (octets[0] == 192 && octets[1] == 168)
}
var args = Array(CommandLine.arguments.dropFirst())
while !args.isEmpty {
    let a = args.removeFirst()
    switch a {
    case "--address":
        guard !args.isEmpty, let id = UUID(uuidString: args.removeFirst()) else { fail("Expected camera UUID") }
        target = id
    case "--restore-url":
        guard !args.isEmpty else { fail("Expected original HTTPS cloud domain") }
        restoreURL = args.removeFirst()
    case "--expected-name":
        guard !args.isEmpty else { fail("Expected camera advertisement name") }
        expectedName = args.removeFirst()
    case "--temporary-url":
        guard !args.isEmpty else { fail("Expected local HTTP URL") }
        temporaryURL = args.removeFirst()
    case "--hold-seconds":
        guard !args.isEmpty, let n = Double(args.removeFirst()), n.isFinite, (5...30).contains(n) else { fail("Hold must be 5..30 seconds") }
        hold = n
    case "--execute": execute = true
    case "--restore-only": restoreOnly = true
    case "--leave-redirected": leaveRedirected = true
    case "--host-controlled": hostControlled = true
    case "--help":
        print("Usage: ble_domain [--address UUID] --expected-name Cam_xxxx --restore-url HTTPS_DOMAIN (--temporary-url http://PRIVATE_IPV4:PORT | --restore-only) [--hold-seconds 5..30] [--leave-redirected | --host-controlled] [--execute]")
        print("Default is an offline plan. Supply --restore-url and --expected-name from the selected camera metadata. No firmware is served or written.")
        print("--leave-redirected omits automatic restoration for a reboot test; requires a subsequent --restore-only --execute, potentially after another SYNC press.")
        print("--host-controlled retains the connection until stdin requests restore; EOF, termination or a 100-second deadline also requests restoration.")
        exit(0)
    default: fail("Unknown option: \(a)")
    }
}
guard ["https://security-app-eu.eufylife.com", "https://security-app.eufylife.com"].contains(restoreURL) else { fail("Explicit supported original cloud URL required") }
guard expectedName.range(of: "^Cam_[0-9a-fA-F]{4}$", options: .regularExpression) != nil else { fail("Expected exact Cam_xxxx advertisement name") }
let cameraID = target
guard restoreOnly != (temporaryURL != nil) else { fail("Choose temporary URL or restore-only") }
guard !(restoreOnly && leaveRedirected) else { fail("Cannot leave redirected in restore-only mode") }
guard !hostControlled || (!restoreOnly && !leaveRedirected) else { fail("Host-controlled mode requires a temporary URL and automatic restoration") }
if let url = temporaryURL, !validateLocalURL(url) { fail("Temporary URL must be http://RFC1918_IPV4:PORT with no path, credentials, query or fragment") }
let messages = restoreOnly ? [restoreURL] : [temporaryURL!, restoreURL]
emit(["mode": execute ? "execute" : "offline_plan", "camera": cameraID?.uuidString ?? "match-account-bluetooth-name",
      "messages": (leaveRedirected ? [temporaryURL!] : messages).map { ["json": String(data: packet($0), encoding: .utf8)!, "bytes": packet($0).count] },
      "hold_seconds": restoreOnly || leaveRedirected ? 0 : (hostControlled ? 100 : hold),
      "host_controlled": hostControlled, "firmware_served": false,
      "automatic_restoration": !restoreOnly && !leaveRedirected,
      "separate_restoration_required": leaveRedirected,
      "restoration_must_be_verified_in_network_traffic": true])
if !execute { exit(0) }
guard CBManager.authorization != .denied && CBManager.authorization != .restricted else { fail("Bluetooth permission unavailable; no write attempted") }

final class Roundtrip: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    enum Phase { case discovering, redirecting, holding, restoring, done }
    var phase = Phase.discovering
    var central: CBCentralManager!
    var device: CBPeripheral?
    var characteristic: CBCharacteristic?
    var buffer = Data()
    var timer: Timer?
    var signalSources: [DispatchSourceSignal] = []
    var redirectAttempted = false
    var redirectReply = false
    var redirectWriteConfirmed = false
    var restoreReply = false
    var restoreWriteConfirmed = false
    var writePending = false
    var hostReady = false

    func start() {
        if hostControlled {
            DispatchQueue.global().async { [self] in
                while let line = readLine() {
                    if line == "restore" { DispatchQueue.main.async { self.restore(reason: "host_requested") } }
                }
                DispatchQueue.main.async {
                    if self.redirectAttempted { self.restore(reason: "host_closed") }
                    else { self.finish("host_closed_before_write", code: 130) }
                }
            }
        }
        for signum in [SIGINT, SIGTERM] {
            signal(signum, SIG_IGN)
            let source = DispatchSource.makeSignalSource(signal: signum, queue: .main)
            source.setEventHandler { [self] in
                if phase == .restoring { return }
                if redirectAttempted { restore(reason: "interrupted") }
                else { finish("interrupted_before_write", code: 130) }
            }
            source.resume()
            signalSources.append(source)
        }
        central = CBCentralManager(delegate: self, queue: nil)
        arm(60) { [self] in finish("discovery_timeout", code: 3) }
    }
    func arm(_ seconds: Double, _ action: @escaping () -> Void) {
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: seconds, repeats: false) { _ in action() }
    }
    func finish(_ reason: String, code: Int32) {
        guard phase != .done else { return }
        phase = .done
        timer?.invalidate()
        central.stopScan()
        emit(["event": reason, "redirect_attempted": redirectAttempted,
              "redirect_reply_received": redirectReply, "restore_reply_received": restoreReply,
              "restore_gatt_write_confirmed": restoreWriteConfirmed,
              "domain_persistence_verified": false,
              "manual_restoration_required": (redirectAttempted || restoreOnly) && !(restoreReply && restoreWriteConfirmed)])
        if let d = device { central.cancelPeripheralConnection(d) }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { exit(code) }
    }
    func send(_ value: String) {
        guard let d = device, let c = characteristic, d.state == .connected else {
            finish("connection_lost", code: 7); return
        }
        let bytes = packet(value)
        guard bytes.count <= d.maximumWriteValueLength(for: .withResponse) else {
            finish("message_exceeds_maximum_write", code: 7); return
        }
        buffer.removeAll()
        writePending = true
        if phase == .restoring { restoreSent = true }
        emit(["event": "domain_write_requested", "value": value, "bytes": bytes.count])
        d.writeValue(bytes, for: c, type: .withResponse)
    }
    func begin() {
        guard phase == .discovering, let d = device else { return }
        // Check BOTH messages fit before the first persistent write.
        guard messages.allSatisfy({ packet($0).count <= d.maximumWriteValueLength(for: .withResponse) }) else {
            finish("message_exceeds_maximum_write", code: 4); return
        }
        if restoreOnly { restore(reason: "restore_only"); return }
        phase = .redirecting
        redirectAttempted = true
        arm(8) { [self] in restore(reason: "redirect_reply_timeout") }
        send(temporaryURL!)
    }
    func restore(reason: String) {
        guard phase != .restoring && phase != .done else { return }
        // This phase prevents another redirect even after errors or interrupts.
        phase = .restoring
        emit(["event": "restoration_started", "reason": reason])
        arm(10) { [self] in finish("restoration_timeout", code: 7) }
        // Wait for an outstanding GATT completion to avoid misattributing it.
        if !writePending { send(restoreURL) }
    }
    func readyForHostIfPossible() {
        guard hostControlled, redirectReply, redirectWriteConfirmed, !hostReady,
              phase == .redirecting || phase == .holding else { return }
        hostReady = true
        phase = .holding
        emit(["event": "redirect_ready", "redirect_reply_received": true,
              "redirect_gatt_write_confirmed": true, "automatic_restore_seconds": 100])
        arm(100) { [self] in restore(reason: "host_deadline") }
    }
    func centralManagerDidUpdateState(_ manager: CBCentralManager) {
        if manager.state == .poweredOn && phase == .discovering {
            // Broad discovery matches the scanner used to identify this camera.
            // UUID AND exact advertisement name are still checked below.
            manager.scanForPeripherals(withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
            emit(["event": "scanning", "seconds": 60])
        } else if manager.state == .poweredOff || manager.state == .unauthorized || manager.state == .unsupported {
            finish("bluetooth_unavailable", code: 7)
        }
    }
    func centralManager(_ manager: CBCentralManager, didDiscover d: CBPeripheral, advertisementData: [String: Any], rssi RSSI: NSNumber) {
        guard phase == .discovering, device == nil else { return }
        if let selected = cameraID, d.identifier != selected { return }
        let name = advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? d.name ?? ""
        guard name.lowercased() == expectedName.lowercased() else {
            if cameraID != nil { finish("advertisement_identity_mismatch", code: 4) }
            return
        }
        if cameraID == nil {
            let services = advertisementData[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID] ?? []
            guard services.contains(serviceID) else { return }
        }
        emit(["event": "camera_selected", "uuid": d.identifier.uuidString, "name": name])
        manager.stopScan()
        device = d
        d.delegate = self
        manager.connect(d)
    }
    func centralManager(_ manager: CBCentralManager, didConnect d: CBPeripheral) { d.discoverServices([serviceID]) }
    func centralManager(_ manager: CBCentralManager, didFailToConnect d: CBPeripheral, error: Error?) { finish("connection_failed", code: 4) }
    func centralManager(_ manager: CBCentralManager, didDisconnectPeripheral d: CBPeripheral, error: Error?) { finish("disconnected", code: 7) }
    func peripheral(_ d: CBPeripheral, didDiscoverServices error: Error?) {
        guard error == nil, let s = d.services?.first(where: { $0.uuid == serviceID }) else { finish("service_missing", code: 4); return }
        d.discoverCharacteristics([characteristicID], for: s)
    }
    func peripheral(_ d: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        guard error == nil, let c = s.characteristics?.first(where: { $0.uuid == characteristicID }),
              c.properties.contains(.write), c.properties.contains(.notify) else { finish("characteristic_missing", code: 4); return }
        characteristic = c
        d.setNotifyValue(true, for: c)
    }
    func peripheral(_ d: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        guard phase == .discovering else { return }
        if let e = error as NSError? {
            emit(["event": "notification_subscription_failed", "domain": e.domain, "code": e.code])
            // Only the exact quirk already observed on this unit is accepted.
            guard e.domain == CBATTErrorDomain && e.code == 10 else { finish("notification_error", code: 4); return }
        } else if !c.isNotifying { finish("notifications_unavailable", code: 4); return }
        begin()
    }
    func peripheral(_ d: CBPeripheral, didWriteValueFor c: CBCharacteristic, error: Error?) {
        guard phase != .done, writePending else { return }
        writePending = false
        if phase == .restoring && !restoreSent {
            send(restoreURL)
            return
        }
        if error != nil {
            if phase == .restoring { finish("restore_write_failed", code: 7) }
            else { restore(reason: "redirect_write_failed") }
            return
        }
        if phase == .restoring { restoreWriteConfirmed = true; completeRestoreIfReady() }
        else {
            redirectWriteConfirmed = true
            emit(["event": "redirect_gatt_write_confirmed"])
            if leaveRedirected && redirectReply { finish("left_redirected_restore_after_reboot_test", code: 0) }
            readyForHostIfPossible()
        }
    }
    // Track which write a completion belongs to; opId 11 itself carries no value.
    var restoreSent = false
    func peripheral(_ d: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        guard phase != .done, c.uuid == characteristicID, error == nil, let bytes = c.value else { return }
        buffer.append(bytes)
        if buffer.count > 1024 { buffer.removeAll(); return }
        while buffer.last == 0 { buffer.removeLast() }
        guard let object = try? JSONSerialization.jsonObject(with: buffer) as? [String: Any] else { return }
        buffer.removeAll()
        guard object["opId"] as? Int == 11 else { return }
        if phase == .redirecting {
            redirectReply = true
            if hostControlled { readyForHostIfPossible(); return }
            if leaveRedirected {
                if redirectWriteConfirmed { finish("left_redirected_restore_after_reboot_test", code: 0) }
                return
            }
            phase = .holding
            emit(["event": "redirect_reply_received", "hold_seconds": hold, "domain_persistence_verified": false])
            arm(hold) { [self] in restore(reason: "hold_elapsed") }
        } else if phase == .restoring && restoreSent {
            restoreReply = true
            completeRestoreIfReady()
        }
    }
    func completeRestoreIfReady() {
        if restoreReply && restoreWriteConfirmed { finish("restore_exchange_completed_verify_network", code: 0) }
    }
}

let session = Roundtrip()
session.start()
RunLoop.main.run()
