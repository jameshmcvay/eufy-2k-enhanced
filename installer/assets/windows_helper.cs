// Windows counterpart of ble_domain.swift, ble_scan.swift and keychain.swift: same
// options, same JSON lines, same exit codes. Built on this PC by the compiler that is
// part of Windows (C# 5), so there is nothing to download and no binary to trust.
//
// domain: persistent writes happen only with --execute; the second one requests
//         restoration. A reply is not proof of persistence. Closing stdin, Ctrl+C or a
//         deadline also requests restoration: Windows has no signal that would do it.
// scan:   looks for the advertisement only; nothing is sent to the camera.
// status: whether this PC's Bluetooth can be used at all.
// keys:   the saved sign-in, encrypted by Windows for this user. Secrets pass over
//         stdin and stdout only.
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using Windows.Devices.Bluetooth;
using Windows.Devices.Bluetooth.Advertisement;
using Windows.Devices.Bluetooth.GenericAttributeProfile;
using Windows.Devices.Radios;
using Windows.Foundation;
using Windows.Storage.Streams;

static class Program {
    public static readonly Guid Service = new Guid("8c858000-0302-41c5-b46e-cf057c562025");
    public static readonly Guid Characteristic = new Guid("8c858000-0302-4d46-bec2-ee689169f628");
    static readonly Stream Out = Console.OpenStandardOutput();
    static readonly object Gate = new object();

    public static JavaScriptSerializer Json() { return new JavaScriptSerializer { MaxJsonLength = 262144 }; }
    /// Names and values alternate.
    public static void Emit(params object[] pairs) {
        var sorted = new SortedDictionary<string, object>(StringComparer.Ordinal);
        for (int i = 0; i < pairs.Length; i += 2) sorted[(string)pairs[i]] = pairs[i + 1];
        Write(Json().Serialize(sorted));
    }
    public static void Write(string text) {
        byte[] line = new UTF8Encoding(false).GetBytes(text + "\n");
        // A closed pipe must not stop a restoration that is under way.
        lock (Gate) { try { Out.Write(line, 0, line.Length); Out.Flush(); } catch (IOException) { } }
    }
    public static Exception Fail(string text) { Emit("error", text); Environment.Exit(2); return new Exception(); }

    /// Windows has no stable identifier of its own for a camera; its Bluetooth address is one.
    public static string Identifier(ulong address) { return "00000000-0000-0000-0000-" + address.ToString("X12"); }

    static int Main(string[] args) {
        Thread.CurrentThread.CurrentCulture = CultureInfo.InvariantCulture; // "1.5" is fifteen in German.
        if (args.Length == 0) throw Fail("Expected domain, scan, status or keys");
        string[] rest = args.Skip(1).ToArray();
        if (args[0] == "domain") return Domain.Run(rest);
        if (args[0] == "scan") return Scan.Run(rest);
        if (args[0] == "status" && rest.Length == 0) return Scan.Status().GetAwaiter().GetResult();
        if (args[0] == "keys" && rest.Length == 0) return Keys.Run();
        throw Fail("Expected domain, scan, status or keys");
    }
}

/// .NET's own versions of these need the Windows SDK to compile.
static class WinRt {
    public static Task<T> Wait<T>(IAsyncOperation<T> operation) {
        var task = new TaskCompletionSource<T>();
        operation.Completed = (o, status) => {
            try {
                if (status == AsyncStatus.Completed) task.TrySetResult(o.GetResults());
                else task.TrySetException(o.ErrorCode ?? new OperationCanceledException());
            } catch (Exception e) { task.TrySetException(e); }
        };
        return task.Task;
    }
    public static IBuffer Buffer(byte[] bytes) { var writer = new DataWriter(); writer.WriteBytes(bytes); return writer.DetachBuffer(); }
    public static byte[] Bytes(IBuffer buffer) { var bytes = new byte[buffer.Length]; if (bytes.Length > 0) DataReader.FromBuffer(buffer).ReadBytes(bytes); return bytes; }
}

/// Windows reports the name and the services of one advertisement in separate events.
class Watcher {
    class Seen { public string Name = ""; public HashSet<Guid> Services = new HashSet<Guid>(); }
    readonly Dictionary<ulong, Seen> seen = new Dictionary<ulong, Seen>();
    readonly BluetoothLEAdvertisementWatcher watcher = new BluetoothLEAdvertisementWatcher { ScanningMode = BluetoothLEScanningMode.Active };
    readonly Action<Action> post;
    readonly Action<ulong, BluetoothAddressType, string, HashSet<Guid>, int> found;
    readonly Action unavailable;
    bool stopped;

    public Watcher(Action<Action> post, Action<ulong, BluetoothAddressType, string, HashSet<Guid>, int> found, Action unavailable) {
        this.post = post; this.found = found; this.unavailable = unavailable;
        watcher.Received += (s, e) => post(() => Received(e));
        watcher.Stopped += (s, e) => post(() => { if (!stopped) { stopped = true; unavailable(); } });
    }
    public async void Start(Action ready) {
        bool on = false;
        try {
            BluetoothAdapter adapter = await WinRt.Wait(BluetoothAdapter.GetDefaultAsync()).ConfigureAwait(false);
            if (adapter != null && adapter.IsLowEnergySupported && adapter.IsCentralRoleSupported) {
                Radio radio = await WinRt.Wait(adapter.GetRadioAsync()).ConfigureAwait(false);
                on = radio != null && radio.State == RadioState.On;
            }
            if (on) watcher.Start();
        } catch (Exception) { on = false; }
        bool usable = on;
        post(() => { if (stopped) return; if (usable) ready(); else { stopped = true; unavailable(); } });
    }
    public void Stop() { if (stopped) return; stopped = true; try { watcher.Stop(); } catch (Exception) { } }

    void Received(BluetoothLEAdvertisementReceivedEventArgs e) {
        if (stopped) return;
        Seen one;
        if (!seen.TryGetValue(e.BluetoothAddress, out one)) {
            if (seen.Count > 4096) seen.Clear();
            seen[e.BluetoothAddress] = one = new Seen();
        }
        if (!string.IsNullOrEmpty(e.Advertisement.LocalName)) one.Name = e.Advertisement.LocalName;
        foreach (Guid id in e.Advertisement.ServiceUuids) one.Services.Add(id);
        found(e.BluetoothAddress, e.BluetoothAddressType, one.Name, one.Services, e.RawSignalStrengthInDBm);
    }
}

/// Everything below runs on one thread; callbacks from Windows only queue work for it.
class Loop {
    readonly BlockingCollection<Action> queue = new BlockingCollection<Action>();
    Timer timer; int generation;
    public void Post(Action work) { queue.Add(work); }
    public void Run() { foreach (Action work in queue.GetConsumingEnumerable()) work(); }
    /// One deadline at a time: a new one replaces the last.
    public void Arm(double seconds, Action action) {
        int mine = ++generation;
        if (timer != null) timer.Dispose();
        timer = new Timer(_ => Post(() => { if (mine == generation) action(); }), null, (long)(seconds * 1000), Timeout.Infinite);
    }
    public void Disarm() { generation++; if (timer != null) timer.Dispose(); }
    public static void Exit(int code) { Thread.Sleep(200); Environment.Exit(code); }
    /// Closing stdin or Ctrl+C means stop; lines go to the handler.
    public void Watch(Action<string> line, Action<string> stop) {
        Console.CancelKeyPress += (s, e) => { e.Cancel = true; Post(() => stop("interrupted")); };
        var reader = new Thread(() => {
            string text;
            while ((text = Console.In.ReadLine()) != null) { string copy = text; Post(() => line(copy)); }
            Post(() => stop("host_closed"));
        });
        reader.IsBackground = true; reader.Start();
    }
}

static class Scan {
    public static async Task<int> Status() {
        bool adapter = false, lowEnergy = false, on = false;
        try {
            BluetoothAdapter a = await WinRt.Wait(BluetoothAdapter.GetDefaultAsync()).ConfigureAwait(false);
            if (a != null) {
                adapter = true; lowEnergy = a.IsLowEnergySupported && a.IsCentralRoleSupported;
                Radio radio = await WinRt.Wait(a.GetRadioAsync()).ConfigureAwait(false);
                on = radio != null && radio.State == RadioState.On;
            }
        } catch (Exception) { }
        Program.Emit("adapter", adapter, "low_energy", lowEnergy, "on", on);
        return adapter && lowEnergy && on ? 0 : 3;
    }
    public static int Run(string[] args) {
        double duration = 30; string expected = null;
        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--timeout" && i + 1 < args.Length && double.TryParse(args[++i], out duration) && duration >= 1 && duration <= 60) continue;
            if (args[i] == "--expected-name" && i + 1 < args.Length && Regex.IsMatch(args[++i], "^Cam_[0-9a-fA-F]{4}\\z")) { expected = args[i].ToLowerInvariant(); continue; }
            Program.Write("Usage: scan [--timeout 1..60] [--expected-name Cam_xxxx]"); return 2;
        }
        var loop = new Loop(); var known = new HashSet<ulong>(); Watcher watcher = null; bool scanning = false, done = false;
        Action<int> finish = code => { done = true; watcher.Stop(); Loop.Exit(code); };
        watcher = new Watcher(loop.Post, (address, type, name, services, rssi) => {
            if (done) return;
            string[] ids = services.Select(x => x.ToString().ToUpperInvariant()).ToArray();
            if (expected != null) {
                if (name.ToLowerInvariant() != expected || !services.Contains(Program.Service)) return;
                Program.Emit("camera_candidate", Program.Identifier(address), "name", name, "services", ids);
                Program.Emit("event", "selected_camera_discovered", "camera_contacted", false);
                finish(0);
            } else if (services.Contains(Program.Service) || new[] { "eufy", "anker", "t8410" }.Any(x => name.ToLowerInvariant().Contains(x))) {
                if (known.Add(address)) Program.Emit("camera_candidate", Program.Identifier(address), "name", name, "services", ids, "rssi", rssi);
            }
        }, () => { if (done) return; Program.Emit("error", "Bluetooth is unavailable; no camera command sent"); finish(3); });
        loop.Watch(x => { }, reason => { if (!done) { Program.Emit("event", "interrupted", "camera_contacted", false); finish(130); } });
        loop.Arm(duration, () => { if (done) return; Program.Emit("event", "timeout", "candidates", known.Count, "probe_sent", false); finish(scanning ? 0 : 2); });
        watcher.Start(() => { scanning = true; Program.Emit("event", "scanning", "seconds", duration, "mode", "discovery only"); });
        loop.Run();
        return 0;
    }
}

class Domain {
    enum Phase { Discovering, Redirecting, Holding, Restoring, Done }
    static readonly string[] Originals = { "https://security-app-eu.eufylife.com", "https://security-app.eufylife.com" };
    const int MaximumWrite = 512; // Longest attribute value; Windows splits longer writes than one packet by itself.

    readonly Loop loop = new Loop();
    string restoreUrl = "", expectedName = "", temporaryUrl, target;
    bool execute, restoreOnly, leaveRedirected, hostControlled;
    double hold = 20;

    Phase phase = Phase.Discovering;
    Watcher watcher;
    BluetoothLEDevice device;
    GattDeviceService service;
    GattCharacteristic characteristic;
    readonly List<byte> buffer = new List<byte>();
    bool selected, redirectAttempted, redirectReply, redirectWriteConfirmed, restoreReply, restoreWriteConfirmed, writePending, hostReady, restoreSent;

    static byte[] Packet(string value) {
        // Both URLs were checked and hold no character that JSON would escape.
        return Encoding.ASCII.GetBytes("{\"msgVer\":2,\"opId\":10,\"value\":\"" + value + "\"}");
    }
    static bool LocalUrl(string value) {
        Match m = Regex.Match(value, "^http://([0-9]{1,3})\\.([0-9]{1,3})\\.([0-9]{1,3})\\.([0-9]{1,3}):([0-9]{4,5})\\z");
        if (!m.Success) return false;
        int[] n = Enumerable.Range(1, 5).Select(i => int.Parse(m.Groups[i].Value)).ToArray();
        if (Enumerable.Range(1, 5).Any(i => n[i - 1].ToString() != m.Groups[i].Value) || n.Take(4).Any(x => x > 255) || n[4] < 1024 || n[4] > 65535) return false;
        return n[0] == 10 || (n[0] == 172 && n[1] >= 16 && n[1] <= 31) || (n[0] == 192 && n[1] == 168);
    }

    public static int Run(string[] args) { return new Domain().Start(args); }
    int Start(string[] args) {
        for (int i = 0; i < args.Length; i++) {
            string a = args[i];
            if (a == "--execute") execute = true;
            else if (a == "--restore-only") restoreOnly = true;
            else if (a == "--leave-redirected") leaveRedirected = true;
            else if (a == "--host-controlled") hostControlled = true;
            else if (i + 1 == args.Length) throw Program.Fail("Unknown or incomplete option: " + a);
            else if (a == "--address") { Guid id; if (!Guid.TryParse(args[++i], out id)) throw Program.Fail("Expected camera UUID"); target = id.ToString().ToUpperInvariant(); }
            else if (a == "--restore-url") restoreUrl = args[++i];
            else if (a == "--expected-name") expectedName = args[++i];
            else if (a == "--temporary-url") temporaryUrl = args[++i];
            else if (a == "--hold-seconds") { if (!double.TryParse(args[++i], out hold) || !(hold >= 5 && hold <= 30)) throw Program.Fail("Hold must be 5..30 seconds"); }
            else throw Program.Fail("Unknown option: " + a);
        }
        if (!Originals.Contains(restoreUrl)) throw Program.Fail("Explicit supported original cloud URL required");
        if (!Regex.IsMatch(expectedName, "^Cam_[0-9a-fA-F]{4}\\z")) throw Program.Fail("Expected exact Cam_xxxx advertisement name");
        if (restoreOnly == (temporaryUrl != null)) throw Program.Fail("Choose temporary URL or restore-only");
        if (restoreOnly && leaveRedirected) throw Program.Fail("Cannot leave redirected in restore-only mode");
        if (hostControlled && (restoreOnly || leaveRedirected)) throw Program.Fail("Host-controlled mode requires a temporary URL and automatic restoration");
        if (temporaryUrl != null && !LocalUrl(temporaryUrl)) throw Program.Fail("Temporary URL must be http://RFC1918_IPV4:PORT with no path, credentials, query or fragment");
        string[] messages = restoreOnly ? new[] { restoreUrl } : leaveRedirected ? new[] { temporaryUrl } : new[] { temporaryUrl, restoreUrl };
        Program.Emit("mode", execute ? "execute" : "offline_plan", "camera", target ?? "match-account-bluetooth-name",
            "messages", messages.Select(m => new Dictionary<string, object> { { "json", Encoding.ASCII.GetString(Packet(m)) }, { "bytes", Packet(m).Length } }).ToArray(),
            "hold_seconds", restoreOnly || leaveRedirected ? 0 : hostControlled ? 100 : hold,
            "host_controlled", hostControlled, "firmware_served", false, "automatic_restoration", !restoreOnly && !leaveRedirected,
            "separate_restoration_required", leaveRedirected, "restoration_must_be_verified_in_network_traffic", true);
        if (!execute) return 0;
        loop.Watch(line => { if (hostControlled && line == "restore") Restore("host_requested"); }, Stop);
        watcher = new Watcher(loop.Post, Discovered, () => { if (!selected) Finish("bluetooth_unavailable", 7); });
        loop.Arm(60, () => Finish("discovery_timeout", 3));
        watcher.Start(() => Program.Emit("event", "scanning", "seconds", 60));
        loop.Run();
        return 0;
    }
    void Stop(string reason) {
        if (phase == Phase.Restoring || phase == Phase.Done) return;
        if (redirectAttempted) Restore(reason); else Finish(reason + "_before_write", 130);
    }
    void Finish(string reason, int code) {
        if (phase == Phase.Done) return;
        phase = Phase.Done;
        loop.Disarm(); watcher.Stop();
        Program.Emit("event", reason, "redirect_attempted", redirectAttempted, "redirect_reply_received", redirectReply,
            "restore_reply_received", restoreReply, "restore_gatt_write_confirmed", restoreWriteConfirmed, "domain_persistence_verified", false,
            "manual_restoration_required", (redirectAttempted || restoreOnly) && !(restoreReply && restoreWriteConfirmed));
        // Disposing closes the link; a helper that hangs here must still exit with its result.
        var closing = new Thread(() => { try { if (service != null) service.Dispose(); if (device != null) device.Dispose(); } catch (Exception) { } });
        closing.IsBackground = true; closing.Start(); closing.Join(2000);
        Loop.Exit(code);
    }

    void Discovered(ulong address, BluetoothAddressType type, string name, HashSet<Guid> services, int rssi) {
        if (phase != Phase.Discovering || selected) return;
        string id = Program.Identifier(address);
        if (target != null && id != target || name == "") return;
        if (!string.Equals(name, expectedName, StringComparison.OrdinalIgnoreCase)) {
            if (target != null) Finish("advertisement_identity_mismatch", 4);
            return;
        }
        if (target == null && !services.Contains(Program.Service)) return;
        selected = true;
        Program.Emit("event", "camera_selected", "uuid", id, "name", name);
        watcher.Stop();
        Connect(address, type);
    }
    /// Nothing is written before Begin, so a first connection that Windows drops is simply tried again.
    async void Connect(ulong address, BluetoothAddressType type) {
        string problem = null; GattCharacteristic ready = null;
        try {
            device = await WinRt.Wait(BluetoothLEDevice.FromBluetoothAddressAsync(address, type)).ConfigureAwait(false);
            if (device == null) problem = "connection_failed";
            for (int attempt = 1; problem == null && ready == null; attempt++) {
                GattDeviceServicesResult found = await WinRt.Wait(device.GetGattServicesForUuidAsync(Program.Service, BluetoothCacheMode.Uncached)).ConfigureAwait(false);
                if (found.Status == GattCommunicationStatus.Success) {
                    service = found.Services.FirstOrDefault();
                    if (service == null) { problem = "service_missing"; break; }
                    GattCharacteristicsResult inside = await WinRt.Wait(service.GetCharacteristicsForUuidAsync(Program.Characteristic, BluetoothCacheMode.Uncached)).ConfigureAwait(false);
                    if (inside.Status == GattCommunicationStatus.Success) {
                        GattCharacteristic c = inside.Characteristics.FirstOrDefault();
                        const GattCharacteristicProperties both = GattCharacteristicProperties.Write | GattCharacteristicProperties.Notify;
                        if (c == null || (c.CharacteristicProperties & both) != both) { problem = "characteristic_missing"; break; }
                        ready = c; break;
                    }
                }
                if (attempt == 3) problem = "connection_failed"; else await Task.Delay(1000).ConfigureAwait(false);
            }
        } catch (Exception) { problem = "connection_failed"; }
        if (problem != null) { loop.Post(() => Finish(problem, 4)); return; }
        loop.Post(() => {
            if (phase != Phase.Discovering) return;
            characteristic = ready;
            device.ConnectionStatusChanged += (d, e) => loop.Post(() => {
                if (d.ConnectionStatus == BluetoothConnectionStatus.Disconnected) Finish("disconnected", 7);
            });
            characteristic.ValueChanged += (c, e) => { byte[] bytes = WinRt.Bytes(e.CharacteristicValue); loop.Post(() => Received(bytes)); };
            Subscribe();
        });
    }
    async void Subscribe() {
        GattCommunicationStatus status = GattCommunicationStatus.Unreachable; int code = 0;
        try {
            GattWriteResult r = await WinRt.Wait(characteristic.WriteClientCharacteristicConfigurationDescriptorWithResultAsync(
                GattClientCharacteristicConfigurationDescriptorValue.Notify)).ConfigureAwait(false);
            status = r.Status; code = r.ProtocolError ?? 0;
        } catch (Exception e) {
            // Windows also reports ATT errors as exceptions: 0x806500xx, with the ATT code in the last byte.
            if (((uint)e.HResult & 0xffffff00) == 0x80650000) { status = GattCommunicationStatus.ProtocolError; code = e.HResult & 0xff; }
        }
        loop.Post(() => {
            if (phase != Phase.Discovering) return;
            if (status != GattCommunicationStatus.Success) {
                Program.Emit("event", "notification_subscription_failed", "domain", status.ToString(), "code", code);
                // Only the exact quirk already observed on this camera is accepted: it has no descriptor to write to.
                if (status != GattCommunicationStatus.ProtocolError || code != 10) { Finish("notification_error", 4); return; }
            }
            Begin();
        });
    }
    void Begin() {
        // Check BOTH messages fit before the first persistent write.
        if (Packet(restoreUrl).Length > MaximumWrite || temporaryUrl != null && Packet(temporaryUrl).Length > MaximumWrite) { Finish("message_exceeds_maximum_write", 4); return; }
        if (restoreOnly) { Restore("restore_only"); return; }
        phase = Phase.Redirecting; redirectAttempted = true;
        loop.Arm(8, () => Restore("redirect_reply_timeout"));
        Send(temporaryUrl);
    }
    void Restore(string reason) {
        // The host may ask before the camera was found or written to: then there is nothing to restore.
        if (phase == Phase.Restoring || phase == Phase.Done) return;
        if (characteristic == null) { Finish("connection_lost", 7); return; }
        // This phase prevents another redirect even after errors or interrupts.
        phase = Phase.Restoring;
        Program.Emit("event", "restoration_started", "reason", reason);
        loop.Arm(10, () => Finish("restoration_timeout", 7));
        // Wait for an outstanding write to avoid misattributing its result.
        if (!writePending) Send(restoreUrl);
    }
    async void Send(string value) {
        byte[] bytes = Packet(value);
        buffer.Clear(); writePending = true;
        if (phase == Phase.Restoring) restoreSent = true;
        Program.Emit("event", "domain_write_requested", "value", value, "bytes", bytes.Length);
        bool ok = false;
        try {
            GattWriteResult r = await WinRt.Wait(characteristic.WriteValueWithResultAsync(WinRt.Buffer(bytes), GattWriteOption.WriteWithResponse)).ConfigureAwait(false);
            ok = r.Status == GattCommunicationStatus.Success;
        } catch (Exception) { }
        loop.Post(() => Written(ok));
    }
    void Written(bool ok) {
        if (phase == Phase.Done || !writePending) return;
        writePending = false;
        if (phase == Phase.Restoring && !restoreSent) { Send(restoreUrl); return; }
        if (!ok) {
            if (phase == Phase.Restoring) Finish("restore_write_failed", 7); else Restore("redirect_write_failed");
            return;
        }
        if (phase == Phase.Restoring) { restoreWriteConfirmed = true; CompleteRestore(); return; }
        redirectWriteConfirmed = true;
        Program.Emit("event", "redirect_gatt_write_confirmed");
        if (leaveRedirected && redirectReply) Finish("left_redirected_restore_after_reboot_test", 0);
        ReadyForHost();
    }
    void Received(byte[] bytes) {
        if (phase == Phase.Done) return;
        buffer.AddRange(bytes);
        if (buffer.Count > 1024) { buffer.Clear(); return; }
        while (buffer.Count > 0 && buffer[buffer.Count - 1] == 0) buffer.RemoveAt(buffer.Count - 1);
        Dictionary<string, object> reply;
        try { reply = Program.Json().DeserializeObject(Encoding.UTF8.GetString(buffer.ToArray())) as Dictionary<string, object>; } catch (Exception) { return; }
        if (reply == null) return;
        buffer.Clear();
        object operation;
        if (!reply.TryGetValue("opId", out operation) || !(operation is int) || (int)operation != 11) return;
        if (phase == Phase.Redirecting) {
            redirectReply = true;
            if (hostControlled) { ReadyForHost(); return; }
            if (leaveRedirected) { if (redirectWriteConfirmed) Finish("left_redirected_restore_after_reboot_test", 0); return; }
            phase = Phase.Holding;
            Program.Emit("event", "redirect_reply_received", "hold_seconds", hold, "domain_persistence_verified", false);
            loop.Arm(hold, () => Restore("hold_elapsed"));
        } else if (phase == Phase.Restoring && restoreSent) { restoreReply = true; CompleteRestore(); }
    }
    void ReadyForHost() {
        if (!hostControlled || !redirectReply || !redirectWriteConfirmed || hostReady || phase != Phase.Redirecting) return;
        hostReady = true; phase = Phase.Holding;
        Program.Emit("event", "redirect_ready", "redirect_reply_received", true, "redirect_gatt_write_confirmed", true, "automatic_restore_seconds", 100);
        loop.Arm(100, () => Restore("host_deadline"));
    }
    void CompleteRestore() { if (restoreReply && restoreWriteConfirmed) Finish("restore_exchange_completed_verify_network", 0); }
}

static class Keys {
    static int Reply(int code, params object[] pairs) { Program.Emit(pairs); return code; }
    public static int Run() {
        string text = new StreamReader(Console.OpenStandardInput(), new UTF8Encoding(false)).ReadToEnd();
        Dictionary<string, object> request = null;
        try { if (text.Length <= 131072) request = Program.Json().DeserializeObject(text) as Dictionary<string, object>; } catch (Exception) { }
        object action = null, account = null, payload = null;
        if (request == null || !request.TryGetValue("action", out action) || !request.TryGetValue("account", out account) ||
            !new object[] { "read", "store", "status", "forget" }.Contains(action) || !(account is string) || !Regex.IsMatch((string)account, "^[A-Za-z0-9_-]{1,32}\\z"))
            return Reply(2, "ok", false, "error", "invalid-keychain-request");
        string folder = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "eufyctl", "sign-in");
        string file = Path.Combine(folder, (string)account + ".bin");
        byte[] purpose = Encoding.ASCII.GetBytes("eufy-native-streaming-installer:" + account);
        try {
            if ((string)action == "store") {
                request.TryGetValue("payload", out payload);
                byte[] data = payload is Dictionary<string, object> ? Encoding.UTF8.GetBytes(Program.Json().Serialize(payload)) : null;
                if (data == null || data.Length > 65536) return Reply(2, "ok", false, "error", "invalid-keychain-payload");
                Directory.CreateDirectory(folder);
                string fresh = file + "." + Guid.NewGuid().ToString("N");
                File.WriteAllBytes(fresh, ProtectedData.Protect(data, purpose, DataProtectionScope.CurrentUser));
                if (File.Exists(file)) File.Replace(fresh, file, null); else File.Move(fresh, file);
                return Reply(0, "ok", true, "stored", true);
            }
            if ((string)action == "forget") { if (File.Exists(file)) File.Delete(file); return Reply(0, "ok", true, "forgotten", true); }
            if (!File.Exists(file)) return Reply(0, "ok", true, "found", false);
            if ((string)action == "status") return Reply(0, "ok", true, "found", true);
            if (new FileInfo(file).Length > 131072) return Reply(2, "ok", false, "error", "invalid-saved-session");
            payload = Program.Json().DeserializeObject(Encoding.UTF8.GetString(ProtectedData.Unprotect(File.ReadAllBytes(file), purpose, DataProtectionScope.CurrentUser)));
            return Reply(0, "ok", true, "found", true, "payload", payload);
        } catch (Exception) { return Reply(1, "ok", false, "error", "keychain-unavailable"); }
    }
}
