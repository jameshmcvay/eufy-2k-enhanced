//! Pairing cryptography for the HomeKit Accessory Protocol: SRP-6a (3072 bit, SHA-512),
//! TLV8 and key derivation. Everything else comes straight from Zig's standard library.
const std = @import("std");
const Sha512 = std.crypto.hash.sha2.Sha512;
const Modulus = std.crypto.ff.Modulus(3072);
pub const ChaCha = std.crypto.aead.chacha_poly.ChaCha20Poly1305;
const Hkdf = std.crypto.kdf.hkdf.HkdfSha512;

pub const number_bytes = 384;
pub const Number = [number_bytes]u8;

// RFC 5054, 3072-bit group; the generator is 5.
const prime: Number = blk: {
    @setEvalBranchQuota(100_000);
    var out: Number = undefined;
    _ = std.fmt.hexToBytes(&out, "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7EDEE386BFB5A899FA5AE9F24117C4B1FE649286651ECE45B3DC2007CB8A163BF0598DA48361C55D39A69163FA8FD24CF5F83655D23DCA3AD961C62F356208552BB9ED529077096966D670C354E4ABC9804F1746C08CA18217C32905E462E36CE3BE39E772C180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF6955817183995497CEA956AE515D2261898FA051015728E5A8AAAC42DAD33170D04507A33A85521ABDF1CBA64ECFB850458DBEF0A8AEA71575D060C7DB3970F85A6E1E4C7ABF5AE8CDB0933D71E8C94E04A25619DCEE3D2261AD2EE6BF12FFA06D98A0864D87602733EC86A64521F2B18177B200CBBE117577A615D6C770988C0BAD946E208E24FA074E5AB3143DB5BFCE0FD108E4B82D120A93AD2CAFFFFFFFFFFFFFFFF") catch unreachable;
    break :blk out;
};
const generator = [_]u8{5};

fn hash(parts: []const []const u8) [64]u8 {
    var h = Sha512.init(.{});
    for (parts) |part| h.update(part);
    return h.finalResult();
}

pub fn equal(a: [64]u8, b: [64]u8) bool {
    return std.crypto.timing_safe.eql([64]u8, a, b);
}

/// One pair-setup attempt, accessory side.
pub const Srp = struct {
    salt: [16]u8,
    secret: [32]u8,
    verifier: Number,
    public: Number,
    key: [64]u8 = undefined,

    pub fn init(code: []const u8, salt: [16]u8, secret: [32]u8) !Srp {
        const n = try Modulus.fromBytes(&prime, .big);
        const g = try Modulus.Fe.fromPrimitive(u8, n, 5);
        const x = hash(&.{ &salt, &hash(&.{ "Pair-Setup:", code }) });
        const v = try n.powWithEncodedExponent(g, &x, .big);
        var self = Srp{ .salt = salt, .secret = secret, .verifier = undefined, .public = undefined };
        try v.toBytes(&self.verifier, .big);
        const k = hash(&.{ &prime, &([_]u8{0} ** (number_bytes - 1) ++ generator) });
        var padded = [_]u8{0} ** number_bytes;
        padded[number_bytes - 64 ..].* = k;
        const kv = n.mul(try Modulus.Fe.fromBytes(n, &padded, .big), v);
        const b = n.add(kv, try n.powWithEncodedExponent(g, &secret, .big));
        try b.toBytes(&self.public, .big);
        return self;
    }

    /// Check the controller's proof. Returns the accessory's proof, or null for a wrong setup code.
    pub fn verify(self: *Srp, client_public: []const u8, client_proof: []const u8) !?[64]u8 {
        if (client_public.len == 0 or client_public.len > number_bytes or client_proof.len != 64) return error.Invalid;
        var padded = [_]u8{0} ** number_bytes;
        @memcpy(padded[number_bytes - client_public.len ..], client_public);
        const n = try Modulus.fromBytes(&prime, .big);
        const a = try Modulus.Fe.fromBytes(n, &padded, .big);
        if (a.isZero()) return error.Invalid;
        const u = hash(&.{ &padded, &self.public });
        const v = try Modulus.Fe.fromBytes(n, &self.verifier, .big);
        const base = n.mul(a, try n.powWithEncodedPublicExponent(v, &u, .big));
        const s = try n.powWithEncodedExponent(base, &self.secret, .big);
        var shared: Number = undefined;
        try s.toBytes(&shared, .big);
        self.key = hash(&.{&shared});
        var group = hash(&.{&prime});
        const hg = hash(&.{&generator});
        for (&group, hg) |*x, y| x.* ^= y;
        const expected = hash(&.{ &group, &hash(&.{"Pair-Setup"}), &self.salt, &padded, &self.public, &self.key });
        if (!equal(expected, client_proof[0..64].*)) return null;
        return hash(&.{ &padded, &expected, &self.key });
    }
};

pub fn derive(secret: []const u8, salt: []const u8, info: []const u8) [32]u8 {
    var out: [32]u8 = undefined;
    Hkdf.expand(&out, info, Hkdf.extract(salt, secret));
    return out;
}

fn messageNonce(label: *const [8]u8) [12]u8 {
    return [_]u8{0} ** 4 ++ label.*;
}

pub fn seal(out: []u8, text: []const u8, label: *const [8]u8, key: [32]u8) []u8 {
    ChaCha.encrypt(out[0..text.len], out[text.len..][0..16], text, "", messageNonce(label), key);
    return out[0 .. text.len + 16];
}

pub fn open(out: []u8, sealed: []const u8, label: *const [8]u8, key: [32]u8) ![]u8 {
    if (sealed.len < 16 or sealed.len - 16 > out.len) return error.Invalid;
    const n = sealed.len - 16;
    try ChaCha.decrypt(out[0..n], sealed[0..n], sealed[n..][0..16].*, "", messageNonce(label), key);
    return out[0..n];
}

pub const Tag = enum(u8) { method = 0, identifier = 1, salt = 2, public_key = 3, proof = 4, encrypted = 5, state = 6, err = 7, signature = 10, permissions = 11, flags = 19, separator = 255, _ };

/// Longest value accepted from a controller is its 384-byte public key or a slightly larger sealed block.
pub const Tlv = struct {
    storage: [1024]u8 = undefined,
    used: usize = 0,
    items: [12]struct { tag: Tag, start: usize, len: usize } = undefined,
    count: usize = 0,

    pub fn parse(self: *Tlv, body: []const u8) !void {
        var at: usize = 0;
        var continues = false;
        while (at < body.len) {
            if (at + 2 > body.len) return error.Invalid;
            const tag: Tag = @enumFromInt(body[at]);
            const len = body[at + 1];
            at += 2;
            if (at + len > body.len or self.used + len > self.storage.len) return error.Invalid;
            if (!(continues and self.items[self.count - 1].tag == tag)) {
                if (self.count == self.items.len) return error.Invalid;
                self.items[self.count] = .{ .tag = tag, .start = self.used, .len = 0 };
                self.count += 1;
            }
            @memcpy(self.storage[self.used..][0..len], body[at..][0..len]);
            self.items[self.count - 1].len += len;
            self.used += len;
            at += len;
            continues = len == 255;
        }
    }

    pub fn get(self: *const Tlv, tag: Tag) ?[]const u8 {
        for (self.items[0..self.count]) |item| if (item.tag == tag) return self.storage[item.start..][0..item.len];
        return null;
    }

    pub fn byte(self: *const Tlv, tag: Tag) ?u8 {
        const value = self.get(tag) orelse return null;
        return if (value.len == 1) value[0] else null;
    }
};

pub const TlvWriter = struct {
    buffer: []u8,
    len: usize = 0,

    pub fn put(self: *TlvWriter, tag: Tag, value: []const u8) void {
        var rest = value;
        while (true) {
            const n: usize = @min(rest.len, 255); // Without the type this is a u8, and 2 + n overflows.
            self.buffer[self.len] = @intFromEnum(tag);
            self.buffer[self.len + 1] = @intCast(n);
            @memcpy(self.buffer[self.len + 2 ..][0..n], rest[0..n]);
            self.len += 2 + n;
            rest = rest[n..];
            if (rest.len == 0) return;
        }
    }

    pub fn written(self: *const TlvWriter) []const u8 {
        return self.buffer[0..self.len];
    }
};
