//! A small HomeKit bridge that runs on the camera and offers pan and tilt as buttons.
//! Apple Home has no pan and tilt control for third-party cameras, so each direction
//! and each saved position is a switch that turns itself off again.
//!
//! It has its own pairing. The camera's vendor HomeKit service is not involved, and
//! nothing here can stop it: this process only sends small requests to the module
//! in the vendor program and works without any internet access.
const std = @import("std");
const posix = std.posix;
const linux = std.os.linux;
const crypto = @import("hap_crypto.zig");
const mdns = @import("mdns.zig");
const Ed25519 = std.crypto.sign.Ed25519;
const X25519 = std.crypto.dh.X25519;

// The library asks for random bytes by itself, for every signature. Its own way needs
// getrandom(), which the camera's Linux 3.10 lacks; it would end the process.
pub const std_options: std.Options = .{ .cryptoRandomSeed = random, .crypto_always_getrandom = true };

const max_connections = 12; // HomeKit requires at least eight.
const max_pairings = 16;
const max_presets = 8;
const max_accessories = 5 + max_presets;
const max_failures = 100;
const press_ms = 1000;
const firmware = "1.0.0";

// ---------------------------------------------------------------- motor control

const Request = extern struct { magic: u32 = 0x315a5450, operation: u32, x: i32 = 0, y: i32 = 0 };
const Reply = extern struct { magic: u32, result: u32, x: i32, y: i32, target_x: i32, target_y: i32, moving: u32, flipped: u32 };
const Operation = enum(u32) { status, by, to, stop };
const result_names = [_][]const u8{ "ok", "parked", "busy", "failed", "invalid" };

const Control = struct {
    fd: posix.socket_t,

    fn init() !Control {
        const fd = try posix.socket(linux.AF.UNIX, linux.SOCK.DGRAM | linux.SOCK.CLOEXEC | linux.SOCK.NONBLOCK, 0);
        // An address of only the family asks the kernel for a private one, so replies can come back.
        const own = linux.sockaddr{ .family = linux.AF.UNIX, .data = undefined };
        try posix.bind(fd, &own, 2);
        return .{ .fd = fd };
    }

    fn call(self: Control, request: Request) ?Reply {
        var reply: Reply = undefined;
        // Discard replies that came after their request had timed out.
        while (posix.recv(self.fd, std.mem.asBytes(&reply), 0)) |_| {} else |_| {}
        var address = linux.sockaddr.un{ .path = [_]u8{0} ** 108 };
        const path = "/tmp/eufy-ptz/control";
        @memcpy(address.path[0..path.len], path);
        _ = posix.sendto(self.fd, std.mem.asBytes(&request), 0, @ptrCast(&address), @sizeOf(linux.sockaddr.un)) catch return null;
        var waiting = [_]posix.pollfd{.{ .fd = self.fd, .events = linux.POLL.IN, .revents = 0 }};
        if ((posix.poll(&waiting, 1500) catch return null) == 0) return null;
        const n = posix.recv(self.fd, std.mem.asBytes(&reply), 0) catch return null;
        return if (n == @sizeOf(Reply) and reply.magic == request.magic) reply else null;
    }
};

// ---------------------------------------------------------------- files

fn readFile(path: [:0]const u8, buffer: []u8) !?[]u8 {
    const fd = posix.openZ(path, .{ .NOFOLLOW = true, .CLOEXEC = true }, 0) catch |e|
        return if (e == error.FileNotFound) null else e;
    defer posix.close(fd);
    var n: usize = 0;
    while (n < buffer.len) {
        const got = try posix.read(fd, buffer[n..]);
        if (got == 0) return buffer[0..n];
        n += got;
    }
    return error.TooLong;
}

fn writeFile(path: [:0]const u8, data: []const u8) !void {
    const fd = try posix.openZ("fresh", .{ .ACCMODE = .WRONLY, .CREAT = true, .TRUNC = true, .NOFOLLOW = true, .CLOEXEC = true }, 0o600);
    {
        defer posix.close(fd);
        var n: usize = 0;
        while (n < data.len) n += try posix.write(fd, data[n..]);
        try posix.fsync(fd);
    }
    try posix.renameZ("fresh", path);
    posix.sync();
}

fn random(buffer: []u8) void {
    const fd = posix.openZ("/dev/urandom", .{ .CLOEXEC = true }, 0) catch posix.exit(4);
    defer posix.close(fd);
    var n: usize = 0;
    while (n < buffer.len) n += posix.read(fd, buffer[n..]) catch posix.exit(4);
}

// ---------------------------------------------------------------- state

const Preset = struct { id: u8, x: i32, y: i32, name: []const u8 };

const Config = struct {
    storage: [2048]u8 = undefined,
    name: []const u8 = "",
    code: []const u8 = "",
    setup_id: []const u8 = "",
    directions: [4][]const u8 = .{""} ** 4, // left, right, up, down
    step_x: i32 = 325,
    step_y: i32 = 170,
    presets: [max_presets]Preset = undefined,
    preset_count: usize = 0,
    digest: [32]u8 = undefined,

    /// The toolkit writes and checks this file; anything unexpected stops the service.
    fn load(self: *Config) !void {
        const text = (try readFile("config", &self.storage)) orelse return error.MissingConfig;
        std.crypto.hash.sha2.Sha256.hash(text, &self.digest, .{});
        var lines = std.mem.splitScalar(u8, text, '\n');
        while (lines.next()) |line| {
            if (line.len == 0) continue;
            const eq = std.mem.indexOfScalar(u8, line, '=') orelse return error.BadConfig;
            const key = line[0..eq];
            const value = line[eq + 1 ..];
            if (value.len == 0 or value.len > 96) return error.BadConfig;
            for ([_][]const u8{ "left", "right", "up", "down" }, 0..) |name, i| {
                if (std.mem.eql(u8, key, name)) self.directions[i] = value;
            }
            if (std.mem.eql(u8, key, "name")) self.name = value;
            if (std.mem.eql(u8, key, "code")) self.code = value;
            if (std.mem.eql(u8, key, "setup_id")) self.setup_id = value;
            if (std.mem.eql(u8, key, "step_x")) self.step_x = try std.fmt.parseInt(i32, value, 10);
            if (std.mem.eql(u8, key, "step_y")) self.step_y = try std.fmt.parseInt(i32, value, 10);
            if (std.mem.eql(u8, key, "preset")) {
                if (self.preset_count == max_presets) return error.BadConfig;
                var parts = std.mem.splitScalar(u8, value, ',');
                const id = try std.fmt.parseInt(u8, parts.next() orelse return error.BadConfig, 10);
                const x = try std.fmt.parseInt(i32, parts.next() orelse return error.BadConfig, 10);
                const y = try std.fmt.parseInt(i32, parts.next() orelse return error.BadConfig, 10);
                if (parts.rest().len == 0) return error.BadConfig;
                self.presets[self.preset_count] = .{ .id = id, .x = x, .y = y, .name = parts.rest() };
                self.preset_count += 1;
            }
        }
        // The mDNS instance is this name, a space and four digits, in a label of at most 63 bytes.
        if (self.name.len == 0 or self.name.len > 58 or self.code.len != 10 or self.setup_id.len != 4) return error.BadConfig;
        for (self.directions) |name| if (name.len == 0) return error.BadConfig;
    }
};

const Identity = extern struct {
    magic: [8]u8 = "PTZHAP1\n".*,
    device: [6]u8,
    reserved: [2]u8 = .{ 0, 0 },
    seed: [32]u8,
    config_digest: [32]u8,
    config_number: u32,
};

const Pairing = extern struct { id: [64]u8, key: [32]u8, id_len: u8, admin: u8, reserved: [2]u8 = .{ 0, 0 } };

const Connection = struct {
    fd: posix.socket_t = -1,
    raw: [2048]u8 = undefined,
    raw_len: usize = 0,
    text: [4096]u8 = undefined,
    text_len: usize = 0,
    secure: bool = false,
    /// Set with pair-verify's last reply, which itself still goes out in the clear.
    secure_next: bool = false,
    read_key: [32]u8 = undefined,
    write_key: [32]u8 = undefined,
    read_count: u64 = 0,
    write_count: u64 = 0,
    shared: [32]u8 = undefined,
    verify_key: [32]u8 = undefined,
    controller_public: [32]u8 = undefined,
    accessory_public: [32]u8 = undefined,
    verifying: bool = false,
    controller: [64]u8 = undefined,
    controller_len: usize = 0,
    admin: bool = false,
    /// One bit per accessory, in the order of `accessories`.
    events: u32 = 0,
    prepared: ?u64 = null,
    prepared_until: i64 = 0,
    last_used: i64 = 0,
    close_after: bool = false,
};

const Setup = struct { owner: ?usize = null, srp: crypto.Srp = undefined, proven: bool = false, started: i64 = 0 };

var config = Config{};
var identity: Identity = undefined;
var key_pair: Ed25519.KeyPair = undefined;
var device_id: [17]u8 = undefined;
var pairings: [max_pairings]Pairing = undefined;
var pairing_count: usize = 0;
var connections = [_]Connection{.{}} ** max_connections;
var setup = Setup{};
var failures: u32 = 0;
var pressed_until = [_]i64{0} ** max_accessories; // 0 means off
var control: Control = undefined;
var body_buffer: [24 * 1024]u8 = undefined;
var stopping = false;
var announce_at: i64 = 0;
var announcements_left: u8 = 0;

fn now() i64 {
    const t = posix.clock_gettime(.MONOTONIC) catch return 0;
    return @as(i64, t.sec) * 1000 + @divTrunc(@as(i64, t.nsec), 1_000_000);
}

fn announce() void {
    announcements_left = 2;
    announce_at = now();
}

fn loadState() !void {
    var buffer: [@sizeOf(Identity) + 1]u8 = undefined;
    if (try readFile("identity", &buffer)) |data| {
        // A damaged identity is an error: a new one would silently break the pairing in Home.
        if (data.len != @sizeOf(Identity) or !std.mem.eql(u8, data[0..8], "PTZHAP1\n")) return error.BadIdentity;
        @memcpy(std.mem.asBytes(&identity), data);
    } else {
        identity = .{ .device = undefined, .seed = undefined, .config_digest = config.digest, .config_number = 1 };
        random(&identity.device);
        random(&identity.seed);
        identity.device[0] = identity.device[0] & 0xfe | 2;
        try writeFile("identity", std.mem.asBytes(&identity));
    }
    if (!std.mem.eql(u8, &identity.config_digest, &config.digest)) {
        // Home reads the accessory list again when this number grows.
        identity.config_digest = config.digest;
        identity.config_number = if (identity.config_number >= 65535) 1 else identity.config_number + 1;
        try writeFile("identity", std.mem.asBytes(&identity));
    }
    key_pair = try Ed25519.KeyPair.generateDeterministic(identity.seed);
    const d = identity.device;
    _ = try std.fmt.bufPrint(&device_id, "{X:0>2}:{X:0>2}:{X:0>2}:{X:0>2}:{X:0>2}:{X:0>2}", .{ d[0], d[1], d[2], d[3], d[4], d[5] });
    var stored: [@sizeOf(Pairing) * max_pairings + 1]u8 = undefined;
    if (try readFile("pairings", &stored)) |data| {
        if (data.len % @sizeOf(Pairing) != 0) return error.BadPairings;
        pairing_count = data.len / @sizeOf(Pairing);
        @memcpy(std.mem.sliceAsBytes(pairings[0..pairing_count]), data);
        for (pairings[0..pairing_count]) |p| if (p.id_len == 0 or p.id_len > 64) return error.BadPairings;
    }
}

fn savePairings() !void {
    try writeFile("pairings", std.mem.sliceAsBytes(pairings[0..pairing_count]));
}

fn findPairing(id: []const u8) ?usize {
    for (pairings[0..pairing_count], 0..) |*p, i| if (std.mem.eql(u8, p.id[0..p.id_len], id)) return i;
    return null;
}

fn addPairing(id: []const u8, key: [32]u8, admin: bool) !void {
    if (pairing_count == max_pairings) return error.Full;
    var p = Pairing{ .id = [_]u8{0} ** 64, .key = key, .id_len = @intCast(id.len), .admin = @intFromBool(admin) };
    @memcpy(p.id[0..id.len], id);
    pairings[pairing_count] = p;
    pairing_count += 1;
    savePairings() catch |e| {
        pairing_count -= 1;
        return e;
    };
}

// ---------------------------------------------------------------- accessories

const Accessory = struct { aid: u32, name: []const u8, action: ?Request };

/// The bridge comes first, then the directions, then the saved positions.
/// Accessory numbers must never be reused for something else, so positions carry their own.
fn accessories(out: *[max_accessories]Accessory) []Accessory {
    const steps = [4][2]i32{ .{ -config.step_x, 0 }, .{ config.step_x, 0 }, .{ 0, config.step_y }, .{ 0, -config.step_y } };
    out[0] = .{ .aid = 1, .name = config.name, .action = null };
    for (config.directions, steps, 0..) |name, step, i|
        out[1 + i] = .{ .aid = @intCast(2 + i), .name = name, .action = .{ .operation = @intFromEnum(Operation.by), .x = step[0], .y = step[1] } };
    for (config.presets[0..config.preset_count], 0..) |p, i|
        out[5 + i] = .{ .aid = 10 + @as(u32, p.id), .name = p.name, .action = .{ .operation = @intFromEnum(Operation.to), .x = p.x, .y = p.y } };
    return out[0 .. 5 + config.preset_count];
}

const on_iid = 9;
const Stream = std.io.FixedBufferStream([]u8);
const Out = Stream.Writer;

fn jsonString(w: Out, text: []const u8) !void {
    try w.writeByte('"');
    for (text) |c| switch (c) {
        '"', '\\' => {
            try w.writeByte('\\');
            try w.writeByte(c);
        },
        0...31 => try w.print("\\u{x:0>4}", .{c}),
        else => try w.writeByte(c),
    };
    try w.writeByte('"');
}

const Info = struct { iid: u32, kind: []const u8, perms: []const u8 = "\"pr\"", format: []const u8 = "string" };
const infos = [_]Info{
    .{ .iid = 2, .kind = "14", .perms = "\"pw\"", .format = "bool" },
    .{ .iid = 3, .kind = "20" },
    .{ .iid = 4, .kind = "21" },
    .{ .iid = 5, .kind = "23" },
    .{ .iid = 6, .kind = "30" },
    .{ .iid = 7, .kind = "52" },
    .{ .iid = on_iid, .kind = "25", .perms = "\"pr\",\"pw\",\"ev\"", .format = "bool" },
    .{ .iid = 10, .kind = "23" },
};
const bridge_version = Info{ .iid = on_iid, .kind = "37" };

fn infoFor(a: Accessory, iid: u64) ?Info {
    if (a.action == null and iid == on_iid) return bridge_version;
    if (a.action == null and iid > on_iid) return null;
    for (infos) |i| if (i.iid == iid) return i;
    return null;
}

fn writeValue(w: Out, a: Accessory, index: usize, iid: u64) !void {
    switch (iid) {
        3 => try w.writeAll("\"eufy-2k-enhanced\""),
        4 => try w.writeAll("\"Pan and tilt\""),
        5, 10 => try jsonString(w, a.name),
        6 => try w.print("\"{s}-{d}\"", .{ device_id, a.aid }),
        7 => try w.writeAll("\"" ++ firmware ++ "\""),
        on_iid => if (a.action == null) try w.writeAll("\"1.1.0\"") else try w.writeAll(if (pressed_until[index] != 0) "true" else "false"),
        else => unreachable,
    }
}

fn writeCharacteristic(w: Out, a: Accessory, index: usize, i: Info) !void {
    try w.print("{{\"iid\":{d},\"type\":\"{s}\",\"perms\":[{s}],\"format\":\"{s}\"", .{ i.iid, i.kind, i.perms, i.format });
    if (i.iid != 2) {
        try w.writeAll(",\"value\":");
        try writeValue(w, a, index, i.iid);
    }
    try w.writeByte('}');
}

fn writeAccessories(w: Out) !void {
    var storage: [max_accessories]Accessory = undefined;
    try w.writeAll("{\"accessories\":[");
    for (accessories(&storage), 0..) |a, index| {
        if (index != 0) try w.writeByte(',');
        try w.print("{{\"aid\":{d},\"services\":[{{\"iid\":1,\"type\":\"3E\",\"characteristics\":[", .{a.aid});
        for (infos[0..6], 0..) |i, n| {
            if (n != 0) try w.writeByte(',');
            try writeCharacteristic(w, a, index, i);
        }
        if (a.action == null) {
            try w.writeAll("]},{\"iid\":8,\"type\":\"A2\",\"characteristics\":[");
            try writeCharacteristic(w, a, index, bridge_version);
        } else {
            try w.writeAll("]},{\"iid\":8,\"type\":\"49\",\"primary\":true,\"characteristics\":[");
            try writeCharacteristic(w, a, index, infos[6]);
            try w.writeByte(',');
            try writeCharacteristic(w, a, index, infos[7]);
        }
        try w.writeAll("]}]}");
    }
    try w.writeAll("]}");
}

// ---------------------------------------------------------------- transport

fn closeConnection(index: usize) void {
    const c = &connections[index];
    if (c.fd >= 0) posix.close(c.fd);
    if (setup.owner == index) setup.owner = null;
    std.crypto.secureZero(u8, std.mem.asBytes(c));
    c.* = .{};
}

fn sendAll(c: *Connection, data: []const u8) !void {
    var rest = data;
    while (rest.len > 0) {
        const n = posix.send(c.fd, rest, linux.MSG.NOSIGNAL) catch |e| {
            // A peer that stopped reading must not hold up the others.
            if (e != error.WouldBlock) return e;
            var waiting = [_]posix.pollfd{.{ .fd = c.fd, .events = linux.POLL.OUT, .revents = 0 }};
            if (try posix.poll(&waiting, 2000) == 0) return error.Slow;
            continue;
        };
        rest = rest[n..];
    }
}

fn counterNonce(count: u64) [12]u8 {
    var nonce = [_]u8{0} ** 12;
    std.mem.writeInt(u64, nonce[4..12], count, .little);
    return nonce;
}

fn transmit(c: *Connection, parts: []const []const u8) !void {
    for (parts) |part| {
        if (!c.secure) {
            try sendAll(c, part);
            continue;
        }
        var rest = part;
        while (rest.len > 0) {
            const n: usize = @min(rest.len, 1024);
            var frame: [2 + 1024 + 16]u8 = undefined;
            std.mem.writeInt(u16, frame[0..2], @intCast(n), .little);
            crypto.ChaCha.encrypt(frame[2..][0..n], frame[2 + n ..][0..16], rest[0..n], frame[0..2], counterNonce(c.write_count), c.write_key);
            c.write_count += 1;
            try sendAll(c, frame[0 .. 2 + n + 16]);
            rest = rest[n..];
        }
    }
}

const json_type = "application/hap+json";
const tlv_type = "application/pairing+tlv8";

fn respond(c: *Connection, status: []const u8, kind: []const u8, body: []const u8) !void {
    var head: [192]u8 = undefined;
    const text = if (body.len == 0)
        try std.fmt.bufPrint(&head, "HTTP/1.1 {s}\r\n\r\n", .{status})
    else
        try std.fmt.bufPrint(&head, "HTTP/1.1 {s}\r\nContent-Type: {s}\r\nContent-Length: {d}\r\n\r\n", .{ status, kind, body.len });
    try transmit(c, &.{ text, body });
}

fn decryptFrames(c: *Connection) !void {
    while (c.raw_len >= 2) {
        const n: usize = std.mem.readInt(u16, c.raw[0..2], .little);
        if (n == 0 or n > 1024) return error.Invalid;
        const whole = 2 + n + 16;
        if (c.raw_len < whole) return;
        if (c.text_len + n > c.text.len) return error.TooLong;
        try crypto.ChaCha.decrypt(c.text[c.text_len..][0..n], c.raw[2..][0..n], c.raw[2 + n ..][0..16].*, c.raw[0..2], counterNonce(c.read_count), c.read_key);
        c.read_count += 1;
        c.text_len += n;
        c.raw_len -= whole;
        std.mem.copyForwards(u8, c.raw[0..c.raw_len], c.raw[whole..][0..c.raw_len]);
    }
}

fn receive(index: usize) !void {
    const c = &connections[index];
    const n = try posix.recv(c.fd, c.raw[c.raw_len..], 0);
    if (n == 0) return error.Closed;
    c.raw_len += n;
    c.last_used = now();
    if (c.secure) try decryptFrames(c) else {
        if (c.raw_len > c.text.len - c.text_len) return error.TooLong;
        @memcpy(c.text[c.text_len..][0..c.raw_len], c.raw[0..c.raw_len]);
        c.text_len += c.raw_len;
        c.raw_len = 0;
    }
    while (c.text_len > 0) {
        const text = c.text[0..c.text_len];
        const head_end = std.mem.indexOf(u8, text, "\r\n\r\n") orelse
            return if (c.text_len == c.text.len) error.TooLong else {};
        var length: usize = 0;
        var lines = std.mem.splitSequence(u8, text[0..head_end], "\r\n");
        const first = lines.next().?;
        while (lines.next()) |line| {
            const colon = std.mem.indexOfScalar(u8, line, ':') orelse continue;
            if (std.ascii.eqlIgnoreCase(line[0..colon], "content-length"))
                length = try std.fmt.parseInt(usize, std.mem.trim(u8, line[colon + 1 ..], " "), 10);
        }
        if (length > c.text.len or head_end + 4 + length > c.text.len) return error.TooLong;
        const total = head_end + 4 + length;
        if (c.text_len < total) return;
        var words = std.mem.splitScalar(u8, first, ' ');
        const method = words.next().?;
        const target = words.next() orelse return error.Invalid;
        try dispatch(index, method, target, text[head_end + 4 .. total]);
        if (c.close_after) return error.Closed;
        c.text_len -= total;
        std.mem.copyForwards(u8, c.text[0..c.text_len], c.text[total..][0..c.text_len]);
        if (c.secure_next) {
            // Nothing may follow before the controller has seen the last reply in the clear.
            if (c.text_len != 0) return error.Invalid;
            c.secure_next = false;
            c.secure = true;
        }
    }
}

// ---------------------------------------------------------------- requests

fn dispatch(index: usize, method: []const u8, target: []const u8, body: []const u8) !void {
    const c = &connections[index];
    const question = std.mem.indexOfScalar(u8, target, '?') orelse target.len;
    const path = target[0..question];
    const query = if (question < target.len) target[question + 1 ..] else "";
    const post = std.mem.eql(u8, method, "POST");
    const put = std.mem.eql(u8, method, "PUT");
    const get = std.mem.eql(u8, method, "GET");
    if (post and std.mem.eql(u8, path, "/pair-setup")) return pairSetup(index, body);
    if (post and std.mem.eql(u8, path, "/pair-verify")) return pairVerify(c, body);
    if (post and std.mem.eql(u8, path, "/identify")) {
        if (pairing_count == 0) return respond(c, "204 No Content", "", "");
        return respond(c, "400 Bad Request", json_type, "{\"status\":-70401}");
    }
    if (!c.secure) return respond(c, "470 Connection Authorization Required", json_type, "{\"status\":-70401}");
    if (post and std.mem.eql(u8, path, "/pairings")) return managePairings(index, body);
    if (get and std.mem.eql(u8, path, "/accessories")) {
        var stream = Stream{ .buffer = &body_buffer, .pos = 0 };
        try writeAccessories(stream.writer());
        return respond(c, "200 OK", json_type, stream.getWritten());
    }
    if (std.mem.eql(u8, path, "/characteristics")) {
        if (get) return readCharacteristics(c, query);
        if (put) return writeCharacteristics(index, body);
    }
    if (put and std.mem.eql(u8, path, "/prepare")) return prepare(c, body);
    return respond(c, "404 Not Found", json_type, "{\"status\":-70409}");
}

const TlvError = enum(u8) { unknown = 1, authentication = 2, max_peers = 4, max_tries = 5, unavailable = 6, busy = 7 };

fn tlvError(c: *Connection, state: u8, code: TlvError) !void {
    return respond(c, "200 OK", tlv_type, &.{ 6, 1, state, 7, 1, @intFromEnum(code) });
}

fn pairSetup(index: usize, body: []const u8) !void {
    const c = &connections[index];
    var in = crypto.Tlv{};
    try in.parse(body);
    var out_buffer: [1024]u8 = undefined;
    var out = crypto.TlvWriter{ .buffer = &out_buffer };
    switch (in.byte(.state) orelse return error.Invalid) {
        1 => {
            if (pairing_count != 0) return tlvError(c, 2, .unavailable);
            if (failures >= max_failures) return tlvError(c, 2, .max_tries);
            // Someone else is in the middle of pairing; an abandoned attempt expires.
            if (setup.owner) |owner| if (owner != index and now() - setup.started < 60_000) return tlvError(c, 2, .busy);
            var salt: [16]u8 = undefined;
            var secret: [32]u8 = undefined;
            random(&salt);
            random(&secret);
            setup = .{ .owner = index, .srp = try crypto.Srp.init(config.code, salt, secret), .started = now() };
            out.put(.state, &.{2});
            out.put(.public_key, &setup.srp.public);
            out.put(.salt, &salt);
        },
        3 => {
            if (setup.owner != index or setup.proven) return tlvError(c, 4, .unknown);
            const public = in.get(.public_key) orelse return error.Invalid;
            const proof = in.get(.proof) orelse return error.Invalid;
            const mine = (setup.srp.verify(public, proof) catch null) orelse {
                setup.owner = null;
                failures += 1;
                return tlvError(c, 4, .authentication);
            };
            setup.proven = true;
            out.put(.state, &.{4});
            out.put(.proof, &mine);
        },
        5 => {
            if (setup.owner != index or !setup.proven) return tlvError(c, 6, .unknown);
            setup.owner = null;
            defer std.crypto.secureZero(u8, std.mem.asBytes(&setup.srp));
            const key = crypto.derive(&setup.srp.key, "Pair-Setup-Encrypt-Salt", "Pair-Setup-Encrypt-Info");
            var plain: [512]u8 = undefined;
            var inner = crypto.Tlv{};
            try inner.parse(crypto.open(&plain, in.get(.encrypted) orelse return error.Invalid, "PS-Msg05", key) catch
                return tlvError(c, 6, .authentication));
            const id = inner.get(.identifier) orelse return error.Invalid;
            const public = inner.get(.public_key) orelse return error.Invalid;
            const signature = inner.get(.signature) orelse return error.Invalid;
            if (id.len == 0 or id.len > 64 or public.len != 32 or signature.len != 64) return error.Invalid;
            const proof = crypto.derive(&setup.srp.key, "Pair-Setup-Controller-Sign-Salt", "Pair-Setup-Controller-Sign-Info");
            verifySignature(signature, &.{ &proof, id, public }, public) catch return tlvError(c, 6, .authentication);
            if (pairing_count != 0) return tlvError(c, 6, .unavailable);
            addPairing(id, public[0..32].*, true) catch return tlvError(c, 6, .unknown);
            const x = crypto.derive(&setup.srp.key, "Pair-Setup-Accessory-Sign-Salt", "Pair-Setup-Accessory-Sign-Info");
            const own_key = key_pair.public_key.toBytes();
            var sub_buffer: [256]u8 = undefined;
            var sub = crypto.TlvWriter{ .buffer = &sub_buffer };
            sub.put(.identifier, &device_id);
            sub.put(.public_key, &own_key);
            sub.put(.signature, &try sign(&.{ &x, &device_id, &own_key }));
            var sealed: [300]u8 = undefined;
            out.put(.state, &.{6});
            out.put(.encrypted, crypto.seal(&sealed, sub.written(), "PS-Msg06", key));
            announce(); // No longer open for pairing.
        },
        else => return error.Invalid,
    }
    try respond(c, "200 OK", tlv_type, out.written());
}

fn verifySignature(signature: []const u8, parts: []const []const u8, public: []const u8) !void {
    var v = try Ed25519.Signature.fromBytes(signature[0..64].*).verifier(try Ed25519.PublicKey.fromBytes(public[0..32].*));
    for (parts) |part| v.update(part);
    try v.verify();
}

fn sign(parts: []const []const u8) ![64]u8 {
    var s = try key_pair.signer(null);
    for (parts) |part| s.update(part);
    return s.finalize().toBytes();
}

fn pairVerify(c: *Connection, body: []const u8) !void {
    var in = crypto.Tlv{};
    try in.parse(body);
    var out_buffer: [512]u8 = undefined;
    var out = crypto.TlvWriter{ .buffer = &out_buffer };
    if (c.secure) return error.Invalid;
    switch (in.byte(.state) orelse return error.Invalid) {
        1 => {
            const public = in.get(.public_key) orelse return error.Invalid;
            if (public.len != 32) return error.Invalid;
            var secret: [32]u8 = undefined;
            random(&secret);
            c.controller_public = public[0..32].*;
            c.accessory_public = try X25519.recoverPublicKey(secret);
            c.shared = try X25519.scalarmult(secret, c.controller_public);
            c.verify_key = crypto.derive(&c.shared, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info");
            c.verifying = true;
            var sub_buffer: [128]u8 = undefined;
            var sub = crypto.TlvWriter{ .buffer = &sub_buffer };
            sub.put(.identifier, &device_id);
            sub.put(.signature, &try sign(&.{ &c.accessory_public, &device_id, &c.controller_public }));
            var sealed: [160]u8 = undefined;
            out.put(.state, &.{2});
            out.put(.public_key, &c.accessory_public);
            out.put(.encrypted, crypto.seal(&sealed, sub.written(), "PV-Msg02", c.verify_key));
        },
        3 => {
            if (!c.verifying) return tlvError(c, 4, .unknown);
            c.verifying = false;
            var plain: [256]u8 = undefined;
            var inner = crypto.Tlv{};
            try inner.parse(crypto.open(&plain, in.get(.encrypted) orelse return error.Invalid, "PV-Msg03", c.verify_key) catch
                return tlvError(c, 4, .authentication));
            const id = inner.get(.identifier) orelse return error.Invalid;
            const signature = inner.get(.signature) orelse return error.Invalid;
            if (signature.len != 64) return error.Invalid;
            const p = pairings[findPairing(id) orelse return tlvError(c, 4, .authentication)];
            verifySignature(signature, &.{ &c.controller_public, id, &c.accessory_public }, &p.key) catch return tlvError(c, 4, .authentication);
            @memcpy(c.controller[0..id.len], id);
            c.controller_len = id.len;
            c.admin = p.admin != 0;
            c.write_key = crypto.derive(&c.shared, "Control-Salt", "Control-Read-Encryption-Key");
            c.read_key = crypto.derive(&c.shared, "Control-Salt", "Control-Write-Encryption-Key");
            c.secure_next = true;
            out.put(.state, &.{4});
        },
        else => return error.Invalid,
    }
    try respond(c, "200 OK", tlv_type, out.written());
}

fn managePairings(index: usize, body: []const u8) !void {
    const c = &connections[index];
    var in = crypto.Tlv{};
    try in.parse(body);
    if (in.byte(.state) != 1) return error.Invalid;
    if (!c.admin) return tlvError(c, 2, .authentication);
    var buffer: [max_pairings * 110 + 16]u8 = undefined;
    var out = crypto.TlvWriter{ .buffer = &buffer };
    out.put(.state, &.{2});
    const id = in.get(.identifier) orelse "";
    switch (in.byte(.method) orelse return error.Invalid) {
        3 => {
            const key = in.get(.public_key) orelse return error.Invalid;
            const admin = (in.byte(.permissions) orelse return error.Invalid) & 1 != 0;
            if (id.len == 0 or id.len > 64 or key.len != 32) return error.Invalid;
            if (findPairing(id)) |at| {
                if (!std.mem.eql(u8, &pairings[at].key, key)) return tlvError(c, 2, .unknown);
                pairings[at].admin = @intFromBool(admin);
                savePairings() catch return tlvError(c, 2, .unknown);
                for (&connections) |*other| {
                    if (other.secure and std.mem.eql(u8, other.controller[0..other.controller_len], id)) other.admin = admin;
                }
            } else addPairing(id, key[0..32].*, admin) catch |e|
                return tlvError(c, 2, if (e == error.Full) .max_peers else .unknown);
        },
        4 => if (findPairing(id)) |at| {
            const before = pairings;
            const count = pairing_count;
            pairing_count -= 1;
            pairings[at] = pairings[pairing_count];
            var admins: usize = 0;
            for (pairings[0..pairing_count]) |p| admins += p.admin;
            // Without an administrator nobody could manage it, so Home has to pair again.
            if (admins == 0) pairing_count = 0;
            savePairings() catch {
                pairings = before;
                pairing_count = count;
                return tlvError(c, 2, .unknown);
            };
            try respond(c, "200 OK", tlv_type, out.written());
            for (&connections, 0..) |*other, i| {
                if (!other.secure or findPairing(other.controller[0..other.controller_len]) != null) continue;
                if (i == index) c.close_after = true else closeConnection(i);
            }
            if (pairing_count == 0) announce();
            return;
        },
        5 => for (pairings[0..pairing_count], 0..) |p, i| {
            if (i != 0) out.put(.separator, "");
            out.put(.identifier, p.id[0..p.id_len]);
            out.put(.public_key, &p.key);
            out.put(.permissions, &.{p.admin});
        },
        else => return error.Invalid,
    }
    try respond(c, "200 OK", tlv_type, out.written());
}

fn hasFlag(query: []const u8, flag: []const u8) bool {
    var parts = std.mem.splitScalar(u8, query, '&');
    while (parts.next()) |part| if (std.mem.eql(u8, part, flag)) return true;
    return false;
}

const bad_request = "{\"status\":-70410}";

fn readCharacteristics(c: *Connection, query: []const u8) !void {
    var parts = std.mem.splitScalar(u8, query, '&');
    const ids = while (parts.next()) |part| {
        if (std.mem.startsWith(u8, part, "id=")) break part[3..];
    } else return respond(c, "400 Bad Request", json_type, bad_request);
    var storage: [max_accessories]Accessory = undefined;
    const list = accessories(&storage);
    // Show "No Response" in Home when the camera cannot move, rather than dead buttons.
    const reachable = control.call(.{ .operation = @intFromEnum(Operation.status) }) != null;
    var failed = false;
    // Once one entry fails every entry needs a status, so the answer is then written again.
    for (0..2) |_| {
        var stream = Stream{ .buffer = &body_buffer, .pos = 0 };
        const w = stream.writer();
        const with_status = failed;
        try w.writeAll("{\"characteristics\":[");
        var items = std.mem.splitScalar(u8, ids, ',');
        var count: usize = 0;
        while (items.next()) |item| : (count += 1) {
            const dot = std.mem.indexOfScalar(u8, item, '.') orelse return respond(c, "400 Bad Request", json_type, bad_request);
            const aid = std.fmt.parseInt(u64, item[0..dot], 10) catch 0;
            const iid = std.fmt.parseInt(u64, item[dot + 1 ..], 10) catch 0;
            if (count != 0) try w.writeByte(',');
            try w.print("{{\"aid\":{d},\"iid\":{d}", .{ aid, iid });
            var status: i32 = -70409;
            for (list, 0..) |a, index| {
                if (a.aid != aid) continue;
                const i = infoFor(a, iid) orelse break;
                if (iid == 2) status = -70405 else if (iid == on_iid and a.action != null and !reachable) status = -70402 else {
                    status = 0;
                    try w.writeAll(",\"value\":");
                    try writeValue(w, a, index, iid);
                    if (hasFlag(query, "type=1")) try w.print(",\"type\":\"{s}\"", .{i.kind});
                    if (hasFlag(query, "perms=1")) try w.print(",\"perms\":[{s}]", .{i.perms});
                    if (hasFlag(query, "meta=1")) try w.print(",\"format\":\"{s}\"", .{i.format});
                    const subscribed = iid == on_iid and c.events >> @intCast(index) & 1 != 0;
                    if (hasFlag(query, "ev=1")) try w.print(",\"ev\":{s}", .{if (subscribed) "true" else "false"});
                }
                break;
            }
            if (status != 0) failed = true;
            if (with_status) try w.print(",\"status\":{d}", .{status});
            try w.writeByte('}');
        }
        try w.writeAll("]}");
        if (failed == with_status)
            return respond(c, if (failed) "207 Multi-Status" else "200 OK", json_type, stream.getWritten());
    }
}

const Write = struct {
    aid: u64,
    iid: u64,
    value: std.json.Value = .null,
    ev: ?bool = null,
};
const WriteRequest = struct { characteristics: []const Write, pid: ?u64 = null };

fn truth(value: std.json.Value) ?bool {
    return switch (value) {
        .bool => |b| b,
        .integer => |i| if (i == 0) false else if (i == 1) true else null,
        else => null,
    };
}

fn writeCharacteristics(index: usize, body: []const u8) !void {
    const c = &connections[index];
    var scratch: [12 * 1024]u8 = undefined;
    var arena = std.heap.FixedBufferAllocator.init(&scratch);
    const request = std.json.parseFromSliceLeaky(WriteRequest, arena.allocator(), body, .{ .ignore_unknown_fields = true }) catch
        return respond(c, "400 Bad Request", json_type, bad_request);
    const items = request.characteristics;
    var statuses: [64]i32 = undefined;
    if (items.len == 0 or items.len > statuses.len) return respond(c, "400 Bad Request", json_type, bad_request);
    // A write that names a prepared transaction is valid only for that one and in time.
    const timely = if (request.pid) |pid| c.prepared == pid and now() <= c.prepared_until else true;
    c.prepared = null;
    var storage: [max_accessories]Accessory = undefined;
    const list = accessories(&storage);
    var failed = false;
    var changed: u32 = 0;
    for (items, statuses[0..items.len]) |item, *status| {
        status.* = if (timely) writeOne(c, list, item, &changed) else -70410;
        if (status.* != 0) failed = true;
    }
    if (failed) {
        var stream = Stream{ .buffer = &body_buffer, .pos = 0 };
        const w = stream.writer();
        try w.writeAll("{\"characteristics\":[");
        for (items, statuses[0..items.len], 0..) |item, status, i| {
            if (i != 0) try w.writeByte(',');
            try w.print("{{\"aid\":{d},\"iid\":{d},\"status\":{d}}}", .{ item.aid, item.iid, status });
        }
        try w.writeAll("]}");
        try respond(c, "207 Multi-Status", json_type, stream.getWritten());
    } else try respond(c, "204 No Content", "", "");
    if (changed != 0) notify(changed, index);
}

fn writeOne(c: *Connection, list: []const Accessory, item: Write, changed: *u32) i32 {
    for (list, 0..) |a, index| {
        if (a.aid != item.aid) continue;
        if (infoFor(a, item.iid) == null) return -70409;
        if (item.iid == 2) return if (truth(item.value) != null) 0 else -70410;
        if (item.iid != on_iid or a.action == null) return if (item.ev != null) -70406 else -70404;
        const bit = @as(u32, 1) << @intCast(index);
        if (item.ev) |wanted| c.events = if (wanted) c.events | bit else c.events & ~bit;
        if (item.value == .null) return if (item.ev != null) 0 else -70410;
        const on = truth(item.value) orelse return -70410;
        // Home still shows the button as on just after a tap, so a quick second tap arrives as "off".
        const again = !on and pressed_until[index] != 0 and a.action.?.operation == @intFromEnum(Operation.by);
        if (!on) pressed_until[index] = 0;
        if (!on and !again) return 0;
        const reply = control.call(a.action.?) orelse return -70402;
        // 2: the Eufy app is moving the lens. Otherwise it is parked because the camera is off.
        if (reply.result != 0) return if (reply.result == 2) -70403 else -70402;
        if (on) pressed_until[index] = now() + press_ms;
        changed.* |= bit;
        return 0;
    }
    return -70409;
}

/// Tell every subscribed controller, except the one whose own write this was.
fn notify(changed: u32, except: ?usize) void {
    var storage: [max_accessories]Accessory = undefined;
    const list = accessories(&storage);
    for (&connections, 0..) |*c, i| {
        if (c.fd < 0 or !c.secure or i == except or c.events & changed == 0) continue;
        sendEvent(c, list, c.events & changed) catch closeConnection(i);
    }
}

fn sendEvent(c: *Connection, list: []const Accessory, changed: u32) !void {
    var buffer: [1024]u8 = undefined;
    var stream = Stream{ .buffer = &buffer, .pos = 0 };
    const w = stream.writer();
    try w.writeAll("{\"characteristics\":[");
    var first = true;
    for (list, 0..) |a, index| {
        if (changed >> @intCast(index) & 1 == 0) continue;
        if (!first) try w.writeByte(',');
        first = false;
        try w.print("{{\"aid\":{d},\"iid\":{d},\"value\":{s}}}", .{ a.aid, on_iid, if (pressed_until[index] != 0) "true" else "false" });
    }
    try w.writeAll("]}");
    const body = stream.getWritten();
    var head: [128]u8 = undefined;
    const text = try std.fmt.bufPrint(&head, "EVENT/1.0 200 OK\r\nContent-Type: {s}\r\nContent-Length: {d}\r\n\r\n", .{ json_type, body.len });
    try transmit(c, &.{ text, body });
}

fn prepare(c: *Connection, body: []const u8) !void {
    var scratch: [1024]u8 = undefined;
    var arena = std.heap.FixedBufferAllocator.init(&scratch);
    const Prepare = struct { ttl: u64, pid: u64 };
    const p = std.json.parseFromSliceLeaky(Prepare, arena.allocator(), body, .{ .ignore_unknown_fields = true }) catch
        return respond(c, "200 OK", json_type, bad_request);
    c.prepared = p.pid;
    c.prepared_until = now() + @as(i64, @intCast(@min(p.ttl, 60_000)));
    return respond(c, "200 OK", json_type, "{\"status\":0}");
}

// ---------------------------------------------------------------- announcement

fn socketAddress(ip: [4]u8, number: u16) linux.sockaddr.in {
    return .{ .port = std.mem.nativeToBig(u16, number), .addr = @bitCast(ip) };
}

const Discovery = struct {
    fd: posix.socket_t,
    interface: []const u8,
    tcp_port: u16,
    address: ?[4]u8 = null,
    last_answer: i64 = -10_000,
    instance: [63]u8 = undefined,
    host: [15]u8 = undefined,
    texts: [3][40]u8 = undefined,
    slices: [9][]const u8 = undefined,

    fn init(interface: []const u8, tcp_port: u16) !Discovery {
        const fd = try posix.socket(linux.AF.INET, linux.SOCK.DGRAM | linux.SOCK.CLOEXEC | linux.SOCK.NONBLOCK, 0);
        const one = std.mem.toBytes(@as(c_int, 1));
        // The vendor's responder also holds this port.
        try posix.setsockopt(fd, linux.SOL.SOCKET, linux.SO.REUSEADDR, &one);
        posix.setsockopt(fd, linux.SOL.SOCKET, linux.SO.REUSEPORT, &one) catch {};
        try posix.setsockopt(fd, linux.IPPROTO.IP, linux.IP.MULTICAST_TTL, &std.mem.toBytes(@as(c_int, 255)));
        const any = socketAddress(.{ 0, 0, 0, 0 }, mdns.port);
        try posix.bind(fd, @ptrCast(&any), @sizeOf(linux.sockaddr.in));
        return .{ .fd = fd, .interface = interface, .tcp_port = tcp_port };
    }

    /// Follow the interface's address: Wi-Fi may come up late, and DHCP may change it.
    fn refresh(self: *Discovery) void {
        var request = [_]u8{0} ** 32; // struct ifreq: name, then a sockaddr_in
        @memcpy(request[0..self.interface.len], self.interface);
        const found = linux.E.init(linux.ioctl(self.fd, 0x8915, @intFromPtr(&request))) == .SUCCESS; // SIOCGIFADDR
        const current: ?[4]u8 = if (found) request[20..24].* else null;
        if (std.meta.eql(current, self.address)) return;
        if (self.address) |old| posix.setsockopt(self.fd, linux.IPPROTO.IP, linux.IP.DROP_MEMBERSHIP, &(mdns.group ++ old)) catch {};
        self.address = null;
        const address = current orelse return;
        posix.setsockopt(self.fd, linux.IPPROTO.IP, linux.IP.ADD_MEMBERSHIP, &(mdns.group ++ address)) catch return;
        posix.setsockopt(self.fd, linux.IPPROTO.IP, linux.IP.MULTICAST_IF, &address) catch return;
        self.address = address;
        announce();
    }

    fn service(self: *Discovery) !?mdns.Service {
        const address = self.address orelse return null;
        const d = identity.device;
        var digest: [64]u8 = undefined;
        var h = std.crypto.hash.sha2.Sha512.init(.{});
        h.update(config.setup_id);
        h.update(&device_id);
        h.final(&digest);
        var setup_hash: [8]u8 = undefined;
        _ = std.base64.standard.Encoder.encode(&setup_hash, digest[0..4]);
        self.slices = .{
            try std.fmt.bufPrint(&self.texts[0], "c#={d}", .{identity.config_number}),
            "ff=0",
            try std.fmt.bufPrint(&self.texts[1], "id={s}", .{device_id}),
            "md=Pan and tilt",
            "pv=1.1",
            "s#=1",
            if (pairing_count == 0) "sf=1" else "sf=0",
            "ci=2",
            try std.fmt.bufPrint(&self.texts[2], "sh={s}", .{setup_hash}),
        };
        return .{
            .instance = try std.fmt.bufPrint(&self.instance, "{s} {X:0>2}{X:0>2}", .{ config.name, d[4], d[5] }),
            .host = try std.fmt.bufPrint(&self.host, "eufy-ptz-{x:0>2}{x:0>2}{x:0>2}", .{ d[3], d[4], d[5] }),
            .address = address,
            .tcp_port = self.tcp_port,
            .txt = &self.slices,
        };
    }

    fn publish(self: *Discovery, goodbye: bool) void {
        const s = (self.service() catch null) orelse return;
        var packet: [1400]u8 = undefined;
        const to = socketAddress(mdns.group, mdns.port);
        _ = posix.sendto(self.fd, mdns.answer(&packet, s, goodbye, null), 0, @ptrCast(&to), @sizeOf(linux.sockaddr.in)) catch {};
        self.last_answer = now();
    }

    fn receiveQuery(self: *Discovery) void {
        var packet: [1500]u8 = undefined;
        var from: linux.sockaddr.in = undefined;
        var length: posix.socklen_t = @sizeOf(linux.sockaddr.in);
        const n = posix.recvfrom(self.fd, &packet, 0, @ptrCast(&from), &length) catch return;
        const s = (self.service() catch null) orelse return;
        var query = mdns.Query{ .id = 0 };
        if (!mdns.asks(packet[0..n], s, &query)) return;
        if (from.port != std.mem.nativeToBig(u16, mdns.port)) {
            // A simple resolver that expects its answer directly.
            var reply: [1400]u8 = undefined;
            _ = posix.sendto(self.fd, mdns.answer(&reply, s, false, &query), 0, @ptrCast(&from), length) catch {};
            // Every answer holds all records, so a query just after one is already answered.
        } else if (now() - self.last_answer >= 250) self.publish(false);
    }
};

// ---------------------------------------------------------------- main

fn onSignal(_: i32) callconv(.c) void {
    stopping = true;
}

fn acceptConnection(listener: posix.socket_t) void {
    const fd = posix.accept(listener, null, null, linux.SOCK.CLOEXEC | linux.SOCK.NONBLOCK) catch return;
    var chosen: ?usize = null;
    for (&connections, 0..) |*c, i| if (c.fd < 0) {
        chosen = i;
        break;
    };
    if (chosen == null) {
        // Give up the longest idle connection, but never a verified one for a stranger.
        for (&connections, 0..) |*c, i| {
            if (c.secure) continue;
            if (chosen == null or c.last_used < connections[chosen.?].last_used) chosen = i;
        }
        if (chosen) |i| closeConnection(i);
    }
    const i = chosen orelse return posix.close(fd);
    const number = std.mem.toBytes;
    posix.setsockopt(fd, linux.IPPROTO.TCP, linux.TCP.NODELAY, &number(@as(c_int, 1))) catch {};
    // Phones disappear without a goodbye.
    posix.setsockopt(fd, linux.SOL.SOCKET, linux.SO.KEEPALIVE, &number(@as(c_int, 1))) catch {};
    posix.setsockopt(fd, linux.IPPROTO.TCP, linux.TCP.KEEPIDLE, &number(@as(c_int, 60))) catch {};
    posix.setsockopt(fd, linux.IPPROTO.TCP, linux.TCP.KEEPINTVL, &number(@as(c_int, 20))) catch {};
    connections[i] = .{ .fd = fd, .last_used = now() };
}

fn serve(interface: []const u8, tcp_port: u16) !void {
    try config.load();
    try loadState();
    control = try Control.init();
    const action = posix.Sigaction{ .handler = .{ .handler = onSignal }, .mask = posix.empty_sigset, .flags = 0 };
    posix.sigaction(linux.SIG.TERM, &action, null);
    posix.sigaction(linux.SIG.INT, &action, null);
    const listener = try posix.socket(linux.AF.INET, linux.SOCK.STREAM | linux.SOCK.CLOEXEC | linux.SOCK.NONBLOCK, 0);
    try posix.setsockopt(listener, linux.SOL.SOCKET, linux.SO.REUSEADDR, &std.mem.toBytes(@as(c_int, 1)));
    const any = socketAddress(.{ 0, 0, 0, 0 }, tcp_port);
    try posix.bind(listener, @ptrCast(&any), @sizeOf(linux.sockaddr.in));
    try posix.listen(listener, 8);
    var discovery = try Discovery.init(interface, tcp_port);
    var next_refresh: i64 = 0;
    while (!stopping) {
        const t = now();
        if (t >= next_refresh) {
            discovery.refresh();
            next_refresh = t + 5000;
            // Verified controllers stay connected; anyone else gets two minutes.
            for (&connections, 0..) |*c, i| if (c.fd >= 0 and !c.secure and t - c.last_used > 120_000) closeConnection(i);
        }
        if (announcements_left > 0 and t >= announce_at) {
            discovery.publish(false);
            announcements_left -= 1;
            announce_at = t + 1000;
        }
        var wake = next_refresh;
        if (announcements_left > 0) wake = @min(wake, announce_at);
        var released: u32 = 0;
        for (&pressed_until, 0..) |*until, i| {
            if (until.* == 0) continue;
            if (t >= until.*) {
                until.* = 0;
                released |= @as(u32, 1) << @intCast(i);
            } else wake = @min(wake, until.*);
        }
        if (released != 0) notify(released, null);
        var waiting: [2 + max_connections]posix.pollfd = undefined;
        waiting[0] = .{ .fd = listener, .events = linux.POLL.IN, .revents = 0 };
        waiting[1] = .{ .fd = discovery.fd, .events = linux.POLL.IN, .revents = 0 };
        for (&connections, waiting[2..]) |*c, *w| w.* = .{ .fd = c.fd, .events = linux.POLL.IN, .revents = 0 };
        // The plain call returns on a signal, so that stopping does not wait for the timeout.
        const ready = linux.poll(&waiting, waiting.len, @intCast(std.math.clamp(wake - t, 0, 5000)));
        if (linux.E.init(ready) != .SUCCESS or ready == 0) continue;
        for (waiting[2..], 0..) |w, i| {
            if (w.revents == 0 or connections[i].fd != w.fd) continue;
            receive(i) catch |e| if (e != error.WouldBlock) closeConnection(i);
        }
        if (waiting[1].revents != 0) discovery.receiveQuery();
        if (waiting[0].revents != 0) acceptConnection(listener);
    }
    discovery.publish(true);
}

fn report(comptime format: []const u8, values: anytype) void {
    var buffer: [256]u8 = undefined;
    const text = std.fmt.bufPrint(&buffer, format, values) catch return;
    _ = posix.write(1, text) catch {};
}

/// `control status|stop`, `control by|to X Y`: the toolkit's own access to the lens.
fn controlCommand(args: []const []const u8) !u8 {
    if (args.len == 0) return 2;
    const operation = std.meta.stringToEnum(Operation, args[0]) orelse return 2;
    const moves = operation == .by or operation == .to;
    if (args.len != @as(usize, if (moves) 3 else 1)) return 2;
    control = try Control.init();
    const reply = control.call(.{
        .operation = @intFromEnum(operation),
        .x = if (moves) try std.fmt.parseInt(i32, args[1], 10) else 0,
        .y = if (moves) try std.fmt.parseInt(i32, args[2], 10) else 0,
    }) orelse {
        report("{{\"result\":\"unavailable\"}}\n", .{});
        return 1;
    };
    report("{{\"result\":\"{s}\",\"x\":{d},\"y\":{d},\"target_x\":{d},\"target_y\":{d},\"moving\":{any},\"flipped\":{any}}}\n", .{
        result_names[@min(reply.result, result_names.len - 1)],
        reply.x,
        reply.y,
        reply.target_x,
        reply.target_y,
        reply.moving != 0,
        reply.flipped != 0,
    });
    return if (reply.result == 0) 0 else 1;
}

pub fn main() u8 {
    var storage: [8][]const u8 = undefined;
    if (std.os.argv.len > storage.len) return 2;
    for (std.os.argv, 0..) |arg, i| storage[i] = std.mem.span(arg);
    const args = storage[0..std.os.argv.len];
    if (args.len >= 2 and std.mem.eql(u8, args[1], "control")) return controlCommand(args[2..]) catch 2;
    if (args.len == 5 and std.mem.eql(u8, args[1], "serve") and args[3].len < 16) {
        _ = linux.syscall1(.umask, 0o077);
        posix.chdir(args[2]) catch return 3;
        serve(args[3], std.fmt.parseInt(u16, args[4], 10) catch return 2) catch |e| {
            report("stopped: {s}\n", .{@errorName(e)});
            return 3;
        };
        return 0;
    }
    report("usage: ptzd serve DIRECTORY INTERFACE PORT | control status|stop|by X Y|to X Y\n", .{});
    return 2;
}
