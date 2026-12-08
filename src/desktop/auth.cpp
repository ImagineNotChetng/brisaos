#include "auth.hpp"

#include <stdio.h>
#include <string.h>

namespace desktop {

namespace {

constexpr uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u,
};

uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

void sha256_compress(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
               static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void sha256_bytes(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    uint8_t buf[64];
    size_t off = 0;
    while (len - off >= 64) {
        sha256_compress(state, data + off);
        off += 64;
    }
    size_t rem = len - off;
    memset(buf, 0, sizeof(buf));
    if (rem > 0) {
        memcpy(buf, data + off, rem);
    }
    buf[rem] = 0x80u;
    if (rem >= 56) {
        sha256_compress(state, buf);
        memset(buf, 0, sizeof(buf));
    }
    uint64_t bit_len = static_cast<uint64_t>(len) * 8ull;
    for (int i = 0; i < 8; i++) {
        buf[56 + i] = static_cast<uint8_t>((bit_len >> (56 - i * 8)) & 0xffu);
    }
    sha256_compress(state, buf);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = static_cast<uint8_t>((state[i] >> 24) & 0xffu);
        out[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16) & 0xffu);
        out[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8) & 0xffu);
        out[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xffu);
    }
}

bool ct_str_eq(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la != lb) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < la; i++) {
        diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    }
    return diff == 0;
}

} // namespace

LocalAuthBackend::LocalAuthBackend() = default;

ui::String LocalAuthBackend::hash_password_hex(const char *salt, const char *password) {
    ui::String msg;
    if (salt && salt[0]) {
        msg.append(salt);
        msg.push_back(':');
    }
    if (password && password[0]) {
        msg.append(password);
    }
    uint8_t digest[32];
    sha256_bytes(reinterpret_cast<const uint8_t *>(msg.c_str()), msg.size(), digest);
    char hex[65];
    static constexpr char HEX[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        hex[i * 2] = HEX[(digest[i] >> 4) & 0x0fu];
        hex[i * 2 + 1] = HEX[digest[i] & 0x0fu];
    }
    hex[64] = '\0';
    return ui::String(hex);
}

bool LocalAuthBackend::load_file(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    records_.clear();
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '#') {
            continue;
        }
        /* Format: username:display_name:salt:sha256_hex */
        char *c1 = strchr(p, ':');
        if (!c1) continue;
        *c1 = '\0';
        char *disp = c1 + 1;
        char *c2 = strchr(disp, ':');
        if (!c2) continue;
        *c2 = '\0';
        char *salt = c2 + 1;
        char *c3 = strchr(salt, ':');
        if (!c3) continue;
        *c3 = '\0';
        char *hash = c3 + 1;

        if (*p == '\0') continue;
        Record r;
        r.info.username = p;
        r.info.display_name = (*disp != '\0') ? disp : p;
        r.salt = salt;
        r.sha256_hex = hash;
        r.info.password_required = !r.sha256_hex.empty();
        records_.push_back(ui::move(r));
    }
    fclose(f);
    return !records_.empty();
}

void LocalAuthBackend::load_default(const char *override_path) {
    if (override_path && override_path[0] && load_file(override_path)) {
        return;
    }
    if (load_file("/etc/winlinux-auth.conf")) {
        return;
    }
    /* Local single-user default until Phase 12.1 multi-user /etc/shadow lands. */
    records_.clear();
    Record def;
    def.info.username = "winlinux";
    def.info.display_name = "WinLinux User";
    def.info.password_required = false;
    records_.push_back(ui::move(def));
}

const UserAccount *LocalAuthBackend::user_at(size_t index) const {
    return index < records_.size() ? &records_[index].info : nullptr;
}

bool LocalAuthBackend::authenticate(const char *username, const char *password) const {
    if (!username || !username[0]) {
        return false;
    }
    for (size_t i = 0; i < records_.size(); i++) {
        if (strcmp(records_[i].info.username.c_str(), username) == 0) {
            if (!records_[i].info.password_required) {
                return true;
            }
            ui::String computed = hash_password_hex(records_[i].salt.c_str(), password ? password : "");
            return ct_str_eq(computed.c_str(), records_[i].sha256_hex.c_str());
        }
    }
    return false;
}

} // namespace desktop
