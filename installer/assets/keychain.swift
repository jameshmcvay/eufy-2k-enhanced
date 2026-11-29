// Private JSON over stdin/stdout only. No credential command-line arguments.
import Foundation
import Security
import LocalAuthentication
import Darwin

func output(_ value: [String: Any], _ code: Int32 = 0) -> Never {
    let data = try! JSONSerialization.data(withJSONObject: value, options: [.sortedKeys])
    FileHandle.standardOutput.write(data)
    FileHandle.standardOutput.write(Data([10]))
    exit(code)
}
let input = FileHandle.standardInput.readDataToEndOfFile()
guard input.count <= 131072,
      let request = try? JSONSerialization.jsonObject(with: input) as? [String: Any],
      let action = request["action"] as? String,
      ["read", "store", "status", "forget"].contains(action),
      let account = request["account"] as? String,
      account.range(of: "^[A-Za-z0-9_-]{1,32}$", options: .regularExpression) != nil else {
    output(["ok": false, "error": "invalid-keychain-request"], 2)
}
let query: [String: Any] = [
    kSecClass as String: kSecClassGenericPassword,
    kSecAttrService as String: "eufy-native-streaming-installer",
    kSecAttrAccount as String: account,
    kSecAttrSynchronizable as String: false
]
var status: OSStatus
switch action {
case "store":
    guard let payload = request["payload"] as? [String: Any],
          let data = try? JSONSerialization.data(withJSONObject: payload),
          data.count <= 65536 else { output(["ok": false, "error": "invalid-keychain-payload"], 2) }
    var item = query
    item[kSecValueData as String] = data
    item[kSecAttrLabel as String] = "Eufy installer session (\(account))"
    item[kSecAttrAccessible as String] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
    status = SecItemAdd(item as CFDictionary, nil)
    if status == errSecDuplicateItem {
        status = SecItemUpdate(query as CFDictionary, [kSecValueData as String: data] as CFDictionary)
    }
    if status == errSecSuccess { output(["ok": true, "stored": true]) }
case "forget":
    status = SecItemDelete(query as CFDictionary)
    if status == errSecSuccess || status == errSecItemNotFound { output(["ok": true, "forgotten": true]) }
default:
    var lookup = query
    lookup[kSecMatchLimit as String] = kSecMatchLimitOne
    if action == "read" { lookup[kSecReturnData as String] = true }
    else {
        lookup[kSecReturnAttributes as String] = true
        let context = LAContext()
        context.interactionNotAllowed = true
        lookup[kSecUseAuthenticationContext as String] = context
    }
    var result: CFTypeRef?
    status = SecItemCopyMatching(lookup as CFDictionary, &result)
    if status == errSecItemNotFound { output(["ok": true, "found": false]) }
    if status == errSecSuccess {
        if action == "status" { output(["ok": true, "found": true]) }
        guard let data = result as? Data, data.count <= 65536,
              let payload = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            output(["ok": false, "error": "invalid-saved-session"], 2)
        }
        output(["ok": true, "found": true, "payload": payload])
    }
}
output(["ok": false, "error": "keychain-unavailable", "status": Int(status)], 1)
