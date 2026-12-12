// util/Crypto.h — 密码哈希 / RSA-OAEP 解密 / SHA256 / 随机令牌（基础设施层，header-only）
//
// 存储哈希定版《文档/密码加密.md》：Argon2id 加盐（libsodium crypto_pwhash_str，
// OPSLIMIT_INTERACTIVE=2 / MEMLIMIT_INTERACTIVE=64MiB，串形如 $argon2id$v=19$...）。
// 旧竞速哈希 pbkdf2$120000$<salt hex>$<dk hex> 仍可验，登录成功后自动重哈希写回。
// 前端密码经 RSA-OAEP-256（OAEP+MGF1 均 SHA-256，与 WebCrypto 对齐）加密传输，
// 私钥 PEM 只经环境变量 XYZTD_RSA_PRIVATE_KEY_FILE 指向的宿主机文件读入，不入仓。
// 会话令牌只存 SHA256(token) 的 hex，明文令牌与明文密码不落库、不记日志。
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <mutex>
#include <semaphore>
#include <string>
#include <string_view>
#include <vector>

#include <fcntl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <sodium.h>

namespace crypto {

inline std::string Hex(const uint8_t* p, size_t n) {
    static const char* k = "0123456789abcdef";
    std::string s;
    s.resize(n * 2);
    for (size_t i = 0; i < n; ++i) { s[2 * i] = k[p[i] >> 4]; s[2 * i + 1] = k[p[i] & 15]; }
    return s;
}
inline bool Unhex(std::string_view s, std::vector<uint8_t>& out) {
    if (s.size() % 2) return false;
    auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.clear();
    for (size_t i = 0; i < s.size(); i += 2) {
        int hi = v(s[i]), lo = v(s[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back((uint8_t)(hi * 16 + lo));
    }
    return true;
}

// 常量时间比较（长度不同也走满较长者，避免时序泄漏）
inline bool ConstTimeEqual(std::string_view a, std::string_view b) {
    size_t n = a.size() > b.size() ? a.size() : b.size();
    uint8_t diff = a.size() == b.size() ? 0 : 1;
    for (size_t i = 0; i < n; ++i) {
        uint8_t x = i < a.size() ? (uint8_t)a[i] : 0;
        uint8_t y = i < b.size() ? (uint8_t)b[i] : 0;
        diff |= (uint8_t)(x ^ y);
    }
    return diff == 0;
}

class Sha256 {
public:
    Sha256() { Reset(); }
    void Reset() {
        h_[0] = 0x6a09e667; h_[1] = 0xbb67ae85; h_[2] = 0x3c6ef372; h_[3] = 0xa54ff53a;
        h_[4] = 0x510e527f; h_[5] = 0x9b05688c; h_[6] = 0x1f83d9ab; h_[7] = 0x5be0cd19;
        len_ = 0; bufLen_ = 0;
    }
    void Update(const uint8_t* p, size_t n) {
        len_ += n;
        while (n) {
            size_t take = 64 - bufLen_ < n ? 64 - bufLen_ : n;
            std::memcpy(buf_ + bufLen_, p, take);
            bufLen_ += take; p += take; n -= take;
            if (bufLen_ == 64) { Block(buf_); bufLen_ = 0; }
        }
    }
    void Update(std::string_view s) { Update((const uint8_t*)s.data(), s.size()); }
    void Final(uint8_t out[32]) {
        uint64_t bits = len_ * 8;
        uint8_t pad = 0x80;
        UpdatePad(&pad, 1);
        uint8_t zero = 0;
        while (bufLen_ != 56) UpdatePad(&zero, 1);
        uint8_t lb[8];
        for (int i = 0; i < 8; ++i) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
        UpdatePad(lb, 8);
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j) out[4 * i + j] = (uint8_t)(h_[i] >> (24 - 8 * j));
    }

private:
    void UpdatePad(const uint8_t* p, size_t n) {  // 同 Update 但不计入 len_
        while (n) {
            size_t take = 64 - bufLen_ < n ? 64 - bufLen_ : n;
            std::memcpy(buf_ + bufLen_, p, take);
            bufLen_ += take; p += take; n -= take;
            if (bufLen_ == 64) { Block(buf_); bufLen_ = 0; }
        }
    }
    static uint32_t Rot(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void Block(const uint8_t* b) {
        static const uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = ((uint32_t)b[4*i] << 24) | ((uint32_t)b[4*i+1] << 16) | ((uint32_t)b[4*i+2] << 8) | b[4*i+3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = Rot(w[i-15], 7) ^ Rot(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = Rot(w[i-2], 17) ^ Rot(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h_[0],bb=h_[1],c=h_[2],d=h_[3],e=h_[4],f=h_[5],g=h_[6],hh=h_[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = Rot(e,6) ^ Rot(e,11) ^ Rot(e,25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = Rot(a,2) ^ Rot(a,13) ^ Rot(a,22);
            uint32_t mj = (a & bb) ^ (a & c) ^ (bb & c);
            uint32_t t2 = S0 + mj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=bb; bb=a; a=t1+t2;
        }
        h_[0]+=a; h_[1]+=bb; h_[2]+=c; h_[3]+=d; h_[4]+=e; h_[5]+=f; h_[6]+=g; h_[7]+=hh;
    }
    uint32_t h_[8];
    uint8_t buf_[64];
    size_t bufLen_ = 0;
    uint64_t len_ = 0;
};

inline void Sha256Of(std::string_view s, uint8_t out[32]) {
    Sha256 h; h.Update(s); h.Final(out);
}
inline std::string Sha256Hex(std::string_view s) {
    uint8_t d[32]; Sha256Of(s, d); return Hex(d, 32);
}

inline void HmacSha256(std::string_view key, const uint8_t* msg, size_t msgLen, uint8_t out[32]) {
    uint8_t k[64] = {0};
    if (key.size() > 64) Sha256Of(key, k);
    else std::memcpy(k, key.data(), key.size());
    uint8_t pad[64];
    for (int i = 0; i < 64; ++i) pad[i] = (uint8_t)(k[i] ^ 0x36);
    Sha256 inner; inner.Update(pad, 64); inner.Update(msg, msgLen);
    uint8_t ih[32]; inner.Final(ih);
    for (int i = 0; i < 64; ++i) pad[i] = (uint8_t)(k[i] ^ 0x5c);
    Sha256 outer; outer.Update(pad, 64); outer.Update(ih, 32);
    outer.Final(out);
}

inline std::vector<uint8_t> Pbkdf2Sha256(std::string_view password,
                                         const uint8_t* salt, size_t saltLen,
                                         int iterations, size_t dkLen) {
    std::vector<uint8_t> dk;
    uint32_t block = 1;
    while (dk.size() < dkLen) {
        std::vector<uint8_t> msg(salt, salt + saltLen);
        for (int i = 3; i >= 0; --i) msg.push_back((uint8_t)(block >> (8 * i)));
        uint8_t u[32], t[32];
        HmacSha256(password, msg.data(), msg.size(), u);
        std::memcpy(t, u, 32);
        for (int i = 1; i < iterations; ++i) {
            HmacSha256(password, u, 32, u);
            for (int j = 0; j < 32; ++j) t[j] ^= u[j];
        }
        size_t take = dkLen - dk.size() < 32 ? dkLen - dk.size() : 32;
        dk.insert(dk.end(), t, t + take);
        ++block;
    }
    return dk;
}

inline bool RandomBytes(uint8_t* p, size_t n) {
    size_t done = 0;
    while (done < n) {
        ssize_t r = ::getrandom(p + done, n - done, 0);
        if (r > 0) { done += (size_t)r; continue; }
        break;  // 转 /dev/urandom 兜底
    }
    if (done == n) return true;
    int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    done = 0;
    while (done < n) {
        ssize_t r = ::read(fd, p + done, n - done);
        if (r <= 0) { ::close(fd); return false; }
        done += (size_t)r;
    }
    ::close(fd);
    return true;
}

// 随机令牌：32 字节熵 → 64 位 hex（明文只发给客户端，库里存其 SHA256）
inline std::string RandomToken() {
    uint8_t b[32];
    if (!RandomBytes(b, sizeof(b))) return {};
    return Hex(b, sizeof(b));
}

// Argon2id 参数（定版）：libsodium INTERACTIVE 档 ops=2 / mem=64MiB，
// 高于 OWASP 最低线（19MiB/t=2），单次约几百毫秒；并发登录每路瞬时占 64MiB。
inline bool SodiumReady() {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] { ok = sodium_init() >= 0; });
    return ok;
}
inline void Wipe(std::string& s) {
    if (!s.empty()) sodium_memzero(s.data(), s.size());
    s.clear();
}

// Argon2id 并发上限 4（每路约 64MiB，防并发登录/注册耗尽内存）；
// 排队最多等 1.5 秒，超时 busy=true 由调用方回 503，不无限排队占线程。
inline std::counting_semaphore<4>& Argon2Gate() {
    static std::counting_semaphore<4> gate(4);
    return gate;
}
struct Argon2Guard {
    bool ok = Argon2Gate().try_acquire_for(std::chrono::milliseconds(1500));
    ~Argon2Guard() { if (ok) Argon2Gate().release(); }
};

// 新哈希一律 Argon2id；失败返回空（调用方 500，绝不降级弱哈希）；busy=排队超时。
inline std::string HashPassword(std::string_view password, bool* busy = nullptr) {
    if (busy) *busy = false;
    if (!SodiumReady()) return {};
    Argon2Guard guard;
    if (!guard.ok) { if (busy) *busy = true; return {}; }
    char out[crypto_pwhash_STRBYTES];
    if (crypto_pwhash_str(out, password.data(), password.size(),
                          crypto_pwhash_OPSLIMIT_INTERACTIVE,
                          crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0)
        return {};
    return out;
}

inline bool IsArgon2id(std::string_view stored) {
    return stored.rfind("$argon2id$", 0) == 0;
}
// 旧格式或参数低于现行档 → 登录成功后重哈希。
inline bool NeedsRehash(std::string_view stored) {
    if (!IsArgon2id(stored)) return true;
    if (!SodiumReady()) return false;
    std::string s(stored);
    return crypto_pwhash_str_needs_rehash(s.c_str(), crypto_pwhash_OPSLIMIT_INTERACTIVE,
                                          crypto_pwhash_MEMLIMIT_INTERACTIVE) == 1;
}

// 验密：$argon2id$ 走 libsodium；旧 pbkdf2$<迭代>$<salt hex>$<dk hex> 兼容
// （迭代数以存储值为准，旧库 120000），其余格式一律拒绝。
inline bool VerifyPassword(std::string_view password, std::string_view stored, bool* busy = nullptr) {
    if (busy) *busy = false;
    if (IsArgon2id(stored)) {
        if (!SodiumReady()) return false;
        Argon2Guard guard;
        if (!guard.ok) { if (busy) *busy = true; return false; }
        std::string s(stored);
        return crypto_pwhash_str_verify(s.c_str(), password.data(), password.size()) == 0;
    }
    std::string_view parts[4];
    size_t start = 0;
    for (int i = 0; i < 4; ++i) {
        size_t p = i < 3 ? stored.find('$', start) : std::string_view::npos;
        if (i < 3 && p == std::string_view::npos) return false;
        parts[i] = stored.substr(start, p == std::string_view::npos ? p : p - start);
        start = p + 1;
    }
    if (parts[0] != "pbkdf2") return false;
    int iter = 0;
    for (char c : parts[1]) {
        if (c < '0' || c > '9') return false;
        iter = iter * 10 + (c - '0');
        if (iter > 10000000) return false;  // 防恶意存储值拖死登录
    }
    std::vector<uint8_t> salt, want;
    if (iter <= 0 || !Unhex(parts[2], salt) || !Unhex(parts[3], want) || salt.empty() || want.empty())
        return false;
    auto dk = Pbkdf2Sha256(password, salt.data(), salt.size(), iter, want.size());
    return ConstTimeEqual(Hex(dk.data(), dk.size()), Hex(want.data(), want.size()));
}

// ---- base64（标准字母表，带填充；解码拒绝非法字符与错位填充）----
inline std::string B64Encode(const uint8_t* p, size_t n) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16;
        if (i + 1 < n) v |= (uint32_t)p[i + 1] << 8;
        if (i + 2 < n) v |= p[i + 2];
        s += k[(v >> 18) & 63];
        s += k[(v >> 12) & 63];
        s += i + 1 < n ? k[(v >> 6) & 63] : '=';
        s += i + 2 < n ? k[v & 63] : '=';
    }
    return s;
}
inline bool B64Decode(std::string_view s, std::vector<uint8_t>& out) {
    auto v = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (s.empty() || s.size() % 4) return false;
    size_t pad = s.back() == '=' ? (s[s.size() - 2] == '=' ? 2 : 1) : 0;
    out.clear();
    for (size_t i = 0; i < s.size(); i += 4) {
        uint32_t acc = 0;
        for (int j = 0; j < 4; ++j) {
            char c = s[i + j];
            if (c == '=') {
                if (i + 4 != s.size() || j < 4 - (int)pad) return false;
                acc <<= 6;
            } else {
                int d = v(c);
                if (d < 0) return false;
                acc = (acc << 6) | (uint32_t)d;
            }
        }
        out.push_back((uint8_t)(acc >> 16));
        if (!(i + 4 == s.size() && pad == 2)) out.push_back((uint8_t)(acc >> 8));
        if (!(i + 4 == s.size() && pad >= 1)) out.push_back((uint8_t)acc);
    }
    return true;
}

// ---- RSA-OAEP-256 前端密码解密 ----
// 私钥 PEM 路径只认环境变量 XYZTD_RSA_PRIVATE_KEY_FILE（部署时服务器生成、
// 文件 600、只读挂载，不入仓）；未配置/读不到 → Available()=false，
// password_enc 与 /api/pubkey 一律 503 fail-closed；明文 password 字段中间件直接拒绝，无兼容路径。
// 加载失败不缓存，下次请求重试（挂载晚到不用重启）；成功后常驻内存。
class RsaKey {
public:
    static RsaKey& Instance() { static RsaKey k; return k; }
    bool Available() { std::lock_guard<std::mutex> g(mu_); return EnsureLoaded(); }
    // 公钥 SPKI DER 的 base64（由私钥导出，前端 WebCrypto importKey("spki")）
    std::string SpkiB64() {
        std::lock_guard<std::mutex> g(mu_);
        return EnsureLoaded() ? spkiB64_ : std::string();
    }
    // 解密 base64 密文 → 明文密码。false=密文非法/解密失败（不区分原因，防 oracle）。
    bool DecryptB64(const std::string& encB64, std::string& plainOut) {
        std::vector<uint8_t> ct;
        if (!B64Decode(encB64, ct)) return false;
        std::lock_guard<std::mutex> g(mu_);
        if (!EnsureLoaded()) return false;
        int keyBytes = EVP_PKEY_get_size(pkey_);
        if (keyBytes <= 0 || ct.size() != (size_t)keyBytes) return false;
        EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new(pkey_, nullptr);
        if (!ctx) return false;
        std::vector<uint8_t> pt((size_t)keyBytes);
        size_t ptLen = pt.size();
        bool ok = EVP_PKEY_decrypt_init(ctx) == 1 &&
                  EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_OAEP_PADDING) == 1 &&
                  EVP_PKEY_CTX_set_rsa_oaep_md(ctx, EVP_sha256()) == 1 &&
                  EVP_PKEY_CTX_set_rsa_mgf1_md(ctx, EVP_sha256()) == 1 &&
                  EVP_PKEY_decrypt(ctx, pt.data(), &ptLen, ct.data(), ct.size()) == 1 &&
                  ptLen > 0 && ptLen <= 1024;
        EVP_PKEY_CTX_free(ctx);
        if (!ok) { sodium_memzero(pt.data(), pt.size()); return false; }
        plainOut.assign((const char*)pt.data(), ptLen);
        sodium_memzero(pt.data(), pt.size());
        if (plainOut.find('\0') != std::string::npos) { Wipe(plainOut); return false; }
        return true;
    }

private:
    RsaKey() = default;
    ~RsaKey() { if (pkey_) EVP_PKEY_free(pkey_); }
    bool EnsureLoaded() {  // 持锁调用
        if (pkey_) return true;
        const char* path = std::getenv("XYZTD_RSA_PRIVATE_KEY_FILE");
        if (!path || !*path) return false;
        struct stat st;
        if (::stat(path, &st) == 0 && (st.st_mode & 0077))
            std::fprintf(stderr, "[crypto] WARN rsa key file %s mode %03o, want 600\n",
                         path, (unsigned)(st.st_mode & 0777));
        std::FILE* f = std::fopen(path, "r");
        if (!f) return false;
        EVP_PKEY* k = PEM_read_PrivateKey(f, nullptr, nullptr, nullptr);
        std::fclose(f);
        if (!k) return false;
        if (EVP_PKEY_base_id(k) != EVP_PKEY_RSA) { EVP_PKEY_free(k); return false; }
        uint8_t* der = nullptr;
        int derLen = i2d_PUBKEY(k, &der);
        if (derLen <= 0 || !der) { EVP_PKEY_free(k); return false; }
        spkiB64_ = B64Encode(der, (size_t)derLen);
        OPENSSL_free(der);
        pkey_ = k;
        std::fprintf(stderr, "[crypto] rsa key loaded (%d bit), pubkey ready\n",
                     EVP_PKEY_get_bits(pkey_));
        return true;
    }
    std::mutex mu_;
    EVP_PKEY* pkey_ = nullptr;
    std::string spkiB64_;
};

}  // namespace crypto
