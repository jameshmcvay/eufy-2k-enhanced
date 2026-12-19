//! A multicast DNS responder for exactly one HomeKit service. It shares port 5353
//! with the vendor's own responder, which keeps announcing the camera itself.
const std = @import("std");

pub const group = [4]u8{ 224, 0, 0, 251 };
pub const port = 5353;
const ttl_host = 120;
const ttl_other = 4500;

pub const Service = struct {
    instance: []const u8,
    host: []const u8,
    address: [4]u8,
    tcp_port: u16,
    txt: []const []const u8,
};

const Writer = struct {
    buffer: []u8,
    len: usize = 0,
    fn bytes(self: *Writer, data: []const u8) void {
        @memcpy(self.buffer[self.len..][0..data.len], data);
        self.len += data.len;
    }
    fn int(self: *Writer, comptime T: type, value: T) void {
        std.mem.writeInt(T, self.buffer[self.len..][0..@sizeOf(T)], value, .big);
        self.len += @sizeOf(T);
    }
    fn name(self: *Writer, labels: []const []const u8) void {
        for (labels) |label| {
            self.int(u8, @intCast(label.len));
            self.bytes(label);
        }
        self.int(u8, 0);
    }
    fn header(self: *Writer, owner: []const []const u8, kind: u16, flush: bool, ttl: u32) usize {
        self.name(owner);
        self.int(u16, kind);
        self.int(u16, if (flush) 0x8001 else 1);
        self.int(u32, ttl);
        self.int(u16, 0);
        return self.len;
    }
    fn finish(self: *Writer, start: usize) void {
        std.mem.writeInt(u16, self.buffer[start - 2 ..][0..2], @intCast(self.len - start), .big);
    }
};

const service_labels = [_][]const u8{ "_hap", "_tcp", "local" };
const browse_labels = [_][]const u8{ "_services", "_dns-sd", "_udp", "local" };

/// All records in one packet. With a legacy query, its id and question are repeated and caches stay short.
pub fn answer(buffer: []u8, service: Service, goodbye: bool, legacy: ?*const Query) []u8 {
    const instance = [_][]const u8{ service.instance, "_hap", "_tcp", "local" };
    const host = [_][]const u8{ service.host, "local" };
    const flush = legacy == null;
    const long: u32 = if (goodbye) 0 else if (legacy != null) 10 else ttl_other;
    const short: u32 = if (goodbye) 0 else if (legacy != null) 10 else ttl_host;
    var w = Writer{ .buffer = buffer };
    w.int(u16, if (legacy) |q| q.id else 0);
    w.int(u16, 0x8400);
    w.int(u16, if (legacy != null) 1 else 0);
    w.int(u16, 5);
    w.int(u16, 0);
    w.int(u16, 0);
    if (legacy) |q| {
        w.name(q.labels());
        w.int(u16, q.kind);
        w.int(u16, 1);
    }
    var start = w.header(&service_labels, 12, false, long);
    w.name(&instance);
    w.finish(start);
    start = w.header(&browse_labels, 12, false, long);
    w.name(&service_labels);
    w.finish(start);
    start = w.header(&instance, 33, flush, short);
    w.int(u32, 0);
    w.int(u16, service.tcp_port);
    w.name(&host);
    w.finish(start);
    start = w.header(&instance, 16, flush, long);
    for (service.txt) |item| {
        w.int(u8, @intCast(item.len));
        w.bytes(item);
    }
    w.finish(start);
    start = w.header(&host, 1, flush, short);
    w.bytes(&service.address);
    w.finish(start);
    return buffer[0..w.len];
}

pub const Query = struct {
    id: u16,
    kind: u16 = 0,
    storage: [256]u8 = undefined,
    parts: [16][]const u8 = undefined,
    count: usize = 0,
    fn labels(self: *const Query) []const []const u8 {
        return self.parts[0..self.count];
    }
};

fn same(a: []const []const u8, b: []const []const u8) bool {
    if (a.len != b.len) return false;
    for (a, b) |x, y| if (!std.ascii.eqlIgnoreCase(x, y)) return false;
    return true;
}

/// Reads one name into query.parts and returns the offset after it.
fn readName(packet: []const u8, offset: usize, query: *Query) !usize {
    var at = offset;
    var after: ?usize = null;
    var used: usize = 0;
    var jumps: usize = 0;
    query.count = 0;
    while (true) {
        if (at >= packet.len) return error.Invalid;
        const len = packet[at];
        if (len & 0xc0 == 0xc0) {
            if (at + 2 > packet.len or jumps == 8) return error.Invalid;
            if (after == null) after = at + 2;
            at = @as(usize, len & 0x3f) << 8 | packet[at + 1];
            jumps += 1;
            continue;
        }
        if (len > 63) return error.Invalid;
        at += 1;
        if (len == 0) return after orelse at;
        if (at + len > packet.len or used + len > query.storage.len or query.count == query.parts.len) return error.Invalid;
        @memcpy(query.storage[used..][0..len], packet[at..][0..len]);
        query.parts[query.count] = query.storage[used..][0..len];
        query.count += 1;
        used += len;
        at += len;
    }
}

/// Whether a packet asks for anything this service publishes; `query` then holds that question.
pub fn asks(packet: []const u8, service: Service, query: *Query) bool {
    if (packet.len < 12 or packet[2] & 0xf8 != 0) return false;
    query.id = std.mem.readInt(u16, packet[0..2], .big);
    const questions = std.mem.readInt(u16, packet[4..6], .big);
    var at: usize = 12;
    var left = @min(questions, 64);
    while (left > 0) : (left -= 1) {
        at = readName(packet, at, query) catch return false;
        if (at + 4 > packet.len) return false;
        query.kind = std.mem.readInt(u16, packet[at..][0..2], .big);
        at += 4;
        const any = query.kind == 255;
        const name = query.labels();
        if ((any or query.kind == 12) and (same(name, &service_labels) or same(name, &browse_labels))) return true;
        if ((any or query.kind == 33 or query.kind == 16) and same(name, &.{ service.instance, "_hap", "_tcp", "local" })) return true;
        if ((any or query.kind == 1) and same(name, &.{ service.host, "local" })) return true;
    }
    return false;
}
