// Native macOS equivalent of ble_preflight.py. No third-party dependencies.
// Default scans only. --address UUID discovers services; --probe sends only
// {"opId":20}. Does not implement domain changes, pairing, or firmware writes.
import Foundation
import CoreBluetooth
import Darwin

let serviceID = CBUUID(string: "8c858000-0302-41c5-b46e-cf057c562025")
let characteristicID = CBUUID(string: "8c858000-0302-4d46-bec2-ee689169f628")
let arguments = Array(CommandLine.arguments.dropFirst())
var target: UUID? = nil
var expectedName: String? = nil
var probe = false
var tryWriteWithoutNotifications = false
var statusOnly = false
var duration: Double = 30

func emit(_ value: [String: Any]) {
    if let data = try? JSONSerialization.data(withJSONObject: value, options: [.sortedKeys]),
       let line = String(data: data, encoding: .utf8) {
        print(line)
        fflush(stdout)
    }
}

func usage(_ code: Int32) -> Never {
    print("Usage: ble_native [--status] [--timeout 1..60] [--address CAMERA_UUID [--probe | --probe-write]]")
    print("Default: scan only. Probe: notification subscription and one acknowledgement command.")
    print("--probe-write also attempts that same command if notification subscription fails; a write ACK is not a camera reply.")
    exit(code)
}

var index = 0
while index < arguments.count {
    switch arguments[index] {
    case "--help": usage(0)
    case "--probe": probe = true
    case "--probe-write": probe = true; tryWriteWithoutNotifications = true
    case "--status": statusOnly = true
    case "--address":
        index += 1
        guard index < arguments.count, let id = UUID(uuidString: arguments[index]) else { usage(2) }
        target = id
    case "--expected-name":
        index += 1
        guard index < arguments.count,
              arguments[index].range(of: "^Cam_[0-9a-fA-F]{4}$", options: .regularExpression) != nil else { usage(2) }
        expectedName = arguments[index].lowercased()
    case "--timeout":
        index += 1
        guard index < arguments.count, let seconds = Double(arguments[index]), seconds >= 1, seconds <= 60 else { usage(2) }
        duration = seconds
    default: usage(2)
    }
    index += 1
}
if probe && target == nil { usage(2) }
if statusOnly && (probe || target != nil) { usage(2) }
if expectedName != nil && (probe || target != nil || statusOnly) { usage(2) }

let authNames = ["notDetermined", "restricted", "denied", "allowedAlways"]
let auth = CBManager.authorization.rawValue
emit(["bluetooth_authorization": auth >= 0 && auth < authNames.count ? authNames[auth] : "unknown"])
if CBManager.authorization == .denied || CBManager.authorization == .restricted {
    emit(["error": "Bluetooth access unavailable. Resolve macOS privacy or execution restrictions before retrying.", "camera_contacted": false])
    exit(3)
}

final class CameraProbe: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    var manager: CBCentralManager!
    var peripheral: CBPeripheral?
    var seen = Set<UUID>()
    var reply = Data()
    var finished = false
    var scanning = false
    var wrote = false
    var writeConfirmed = false

    func errorDetails(_ error: Error?) -> [String: Any] {
        guard let error = error as NSError? else { return [:] }
        return ["domain": error.domain, "code": error.code, "description": error.localizedDescription]
    }

    func sendProbe(_ device: CBPeripheral, _ char: CBCharacteristic) {
        guard !finished && !wrote else { return }
        wrote = true
        emit(["event": "probe_write_requested", "opId": 20, "notification_enabled": char.isNotifying])
        device.writeValue(Data("{\"opId\":20}".utf8), for: char, type: .withResponse)
        Timer.scheduledTimer(withTimeInterval: 10, repeats: false) { [self] _ in
            finish(["event": "reply_timeout", "probe_sent": wrote,
                    "gatt_write_confirmed": writeConfirmed, "acknowledged": false], code: 5)
        }
    }

    func start() {
        manager = CBCentralManager(delegate: self, queue: nil)
        Timer.scheduledTimer(withTimeInterval: duration, repeats: false) { [self] _ in
            finish(["event": "timeout", "candidates": seen.count, "probe_sent": wrote,
                    "gatt_write_confirmed": writeConfirmed], code: target == nil && scanning ? 0 : 2)
        }
    }

    func finish(_ result: [String: Any], code: Int32 = 0) {
        guard !finished else { return }
        finished = true
        if manager.state == .poweredOn { manager.stopScan() }
        if let device = peripheral { manager.cancelPeripheralConnection(device) }
        emit(result)
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { exit(code) }
    }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        let names = ["unknown", "resetting", "unsupported", "unauthorized", "poweredOff", "poweredOn"]
        let state = central.state.rawValue
        emit(["bluetooth_state": state >= 0 && state < names.count ? names[state] : "unknown"])
        if central.state == .poweredOn {
            if statusOnly { finish(["ready": true]); return }
            guard !scanning else { return }
            scanning = true
            central.scanForPeripherals(withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])
            emit(["event": "scanning", "seconds": duration, "mode": target == nil ? "discovery only" : (probe ? "acknowledgement probe" : "service discovery")])
        } else if central.state == .unauthorized || central.state == .unsupported || central.state == .poweredOff {
            finish(["error": "Bluetooth is unavailable; no camera command sent"], code: 3)
        }
    }

    func centralManager(_ central: CBCentralManager, didDiscover device: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        guard !finished && peripheral == nil else { return }
        let ids = advertisementData[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID] ?? []
        let name = advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? device.name ?? ""
        if let expected = expectedName {
            guard name.lowercased() == expected, ids.contains(serviceID) else { return }
            emit(["camera_candidate": device.identifier.uuidString, "name": name,
                  "services": ids.map { $0.uuidString }])
            finish(["event": "selected_camera_discovered", "camera_contacted": false])
            return
        }
        if let selected = target {
            guard device.identifier == selected else { return }
            central.stopScan()
            peripheral = device
            device.delegate = self
            central.connect(device, options: nil)
        } else if ids.contains(serviceID) || ["eufy", "anker", "t8410"].contains(where: { name.lowercased().contains($0) }) {
            guard seen.insert(device.identifier).inserted else { return }
            emit(["camera_candidate": device.identifier.uuidString, "name": name,
                  "services": ids.map { $0.uuidString }, "rssi": RSSI])
        }
    }

    func centralManager(_ central: CBCentralManager, didConnect device: CBPeripheral) {
        device.discoverServices([serviceID])
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect device: CBPeripheral, error: Error?) {
        finish(["error": "Connection failed", "details": errorDetails(error), "probe_sent": false], code: 4)
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral device: CBPeripheral, error: Error?) {
        if !finished { finish(["error": "Disconnected before completion", "details": errorDetails(error),
                               "probe_sent": wrote, "gatt_write_confirmed": writeConfirmed], code: 4) }
    }

    func peripheral(_ device: CBPeripheral, didDiscoverServices error: Error?) {
        guard error == nil, let service = device.services?.first(where: { $0.uuid == serviceID }) else {
            finish(["error": "Expected service absent or service discovery failed", "probe_sent": false], code: 4); return
        }
        device.discoverCharacteristics([characteristicID], for: service)
    }

    func peripheral(_ device: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard error == nil, let char = service.characteristics?.first(where: { $0.uuid == characteristicID }) else {
            finish(["error": "Expected characteristic absent or discovery failed", "probe_sent": false], code: 4); return
        }
        emit(["service": service.uuid.uuidString, "characteristic": char.uuid.uuidString,
              "properties": char.properties.rawValue,
              "max_write_with_response": device.maximumWriteValueLength(for: .withResponse),
              "max_write_without_response": device.maximumWriteValueLength(for: .withoutResponse)])
        device.discoverDescriptors(for: char)
    }

    func peripheral(_ device: CBPeripheral, didDiscoverDescriptorsFor char: CBCharacteristic, error: Error?) {
        guard !finished && char.uuid == characteristicID else { return }
        emit(["event": "descriptors_discovered", "descriptors": (char.descriptors ?? []).map { $0.uuid.uuidString },
              "details": errorDetails(error)])
        guard error == nil else {
            finish(["error": "Descriptor discovery failed", "details": errorDetails(error), "probe_sent": false], code: 4); return
        }
        if !probe { finish(["service_discovery_succeeded": true, "probe_sent": false]); return }
        guard char.properties.contains(.write) && char.properties.contains(.notify) else {
            finish(["error": "Expected write and notify properties absent", "probe_sent": false], code: 4); return
        }
        device.setNotifyValue(true, for: char)
    }

    func peripheral(_ device: CBPeripheral, didUpdateNotificationStateFor char: CBCharacteristic, error: Error?) {
        guard !finished && !wrote else { return }
        guard error == nil && char.isNotifying else {
            emit(["error": "Notification subscription failed", "details": errorDetails(error),
                  "is_notifying": char.isNotifying, "probe_sent": false])
            // Do not treat an authentication/encryption error as a missing-descriptor quirk.
            let nsError = error as NSError?
            let attSecurityError = nsError?.domain == CBATTErrorDomain && [5, 8, 12, 15].contains(nsError?.code ?? -1)
            if tryWriteWithoutNotifications && !attSecurityError && device.state == .connected {
                sendProbe(device, char)
            } else {
                finish(["event": "stopped_before_probe", "probe_sent": false], code: 4)
            }
            return
        }
        sendProbe(device, char)
    }

    func peripheral(_ device: CBPeripheral, didWriteValueFor char: CBCharacteristic, error: Error?) {
        guard !finished && char.uuid == characteristicID else { return }
        if error != nil {
            finish(["error": "Acknowledgement command write failed", "details": errorDetails(error),
                    "probe_sent": wrote, "gatt_write_confirmed": false], code: 4)
        } else {
            writeConfirmed = true
            emit(["event": "gatt_write_confirmed", "opId": 20, "acknowledged": false])
        }
    }

    func peripheral(_ device: CBPeripheral, didUpdateValueFor char: CBCharacteristic, error: Error?) {
        guard !finished && wrote && char.uuid == characteristicID, error == nil, let data = char.value else { return }
        reply.append(data)
        if reply.count > 1024 { reply.removeAll(); return }
        while reply.last == 0 { reply.removeLast() }
        guard let object = try? JSONSerialization.jsonObject(with: reply) as? [String: Any] else { return }
        reply.removeAll()
        guard object["opId"] as? Int == 21 else { return }
        var result: [String: Any] = ["acknowledged": true, "probe_sent": true, "gatt_write_confirmed": writeConfirmed]
        for key in ["opId", "msgVer", "opCode"] { if let value = object[key] { result[key] = value } }
        finish(result)
    }
}

let session = CameraProbe()
session.start()
RunLoop.main.run()
