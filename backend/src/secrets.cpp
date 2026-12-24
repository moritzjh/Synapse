#include "secrets.hpp"

#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include "sha256.hpp"

#if defined(_WIN32)
#include <windows.h>
#include <dpapi.h>
#endif

namespace fs = std::filesystem;

namespace secrets {

std::string random_bytes(size_t n) {
  std::random_device rd;  // /dev/urandom on Linux and macOS, RtlGenRandom with MSVC
  std::string out(n, '\0');
  for (size_t i = 0; i < n; i += 4) {
    uint32_t v = rd();
    for (size_t j = 0; j < 4 && i + j < n; j++) out[i + j] = static_cast<char>(v >> (8 * j));
  }
  return out;
}

bool equal(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); i++) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  return diff == 0;
}

namespace {

constexpr std::string_view kPrefix = "enc:v1:";

inline uint32_t rotl(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
inline uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

void quarter(uint32_t* s, int a, int b, int c, int d) {
  s[a] += s[b], s[d] = rotl(s[d] ^ s[a], 16);
  s[c] += s[d], s[b] = rotl(s[b] ^ s[c], 12);
  s[a] += s[b], s[d] = rotl(s[d] ^ s[a], 8);
  s[c] += s[d], s[b] = rotl(s[b] ^ s[c], 7);
}

std::string as_string(const std::array<uint8_t, 32>& a) { return std::string(reinterpret_cast<const char*>(a.data()), a.size()); }

#if defined(_WIN32)
std::string dpapi(std::string_view in, bool protect) {
  DATA_BLOB input{static_cast<DWORD>(in.size()), reinterpret_cast<BYTE*>(const_cast<char*>(in.data()))};
  DATA_BLOB output{};
  BOOL ok = protect ? CryptProtectData(&input, L"Synapse", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
                    : CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
  if (!ok) throw std::runtime_error("DPAPI failed");
  std::string out(reinterpret_cast<char*>(output.pbData), output.cbData);
  LocalFree(output.pbData);
  return out;
}
#endif

// The master key; created on first use.
std::string master_key(const fs::path& dir, bool create) {
  fs::path file = dir / "secret.key";
  std::error_code ec;
  if (fs::exists(file, ec)) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::string raw = ss.str();
#if defined(_WIN32)
    raw = dpapi(raw, false);
#endif
    if (raw.size() != 32) throw std::runtime_error("secret.key is damaged");
    return raw;
  }
  if (!create) throw std::runtime_error("secret.key is missing");
  std::string key = random_bytes(32);
  std::string stored = key;
#if defined(_WIN32)
  stored = dpapi(key, true);
#endif
  fs::create_directories(dir, ec);
  fs::path tmp = file;
  tmp += ".tmp";
  {
    fs::remove(tmp, ec);
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, ec);  // before there is anything to read
    out.write(stored.data(), static_cast<std::streamsize>(stored.size()));
    if (!out) throw std::runtime_error("cannot write secret.key");
  }
  fs::rename(tmp, file);
  return key;
}

}  // namespace

std::array<uint8_t, 32> hmac_sha256(std::string_view key, std::string_view data) {
  std::string k(key);
  if (k.size() > 64) {
    Sha256 h;
    h.update(k.data(), k.size());
    k = as_string(h.digest());
  }
  k.resize(64, '\0');
  std::string ipad(64, '\0'), opad(64, '\0');
  for (int i = 0; i < 64; i++) {
    ipad[i] = static_cast<char>(k[i] ^ 0x36);
    opad[i] = static_cast<char>(k[i] ^ 0x5c);
  }
  Sha256 inner;
  inner.update(ipad.data(), 64);
  inner.update(data.data(), data.size());
  auto ih = inner.digest();
  Sha256 outer;
  outer.update(opad.data(), 64);
  outer.update(ih.data(), ih.size());
  return outer.digest();
}

std::string derive(std::string_view purpose, const fs::path& dir, bool create) {
  return as_string(hmac_sha256(master_key(dir, create), purpose));
}

std::string pbkdf2_sha256(std::string_view password, std::string_view salt, int iterations) {
  std::string k(password);
  if (k.size() > 64) {
    Sha256 h;
    h.update(k.data(), k.size());
    k = as_string(h.digest());
  }
  k.resize(64, '\0');
  // the keyed first blocks are the same in every round
  Sha256 inner, outer;
  for (auto& c : k) c = static_cast<char>(c ^ 0x36);
  inner.update(k.data(), 64);
  for (auto& c : k) c = static_cast<char>(c ^ 0x36 ^ 0x5c);
  outer.update(k.data(), 64);
  auto mac = [&](const void* data, size_t len) {
    Sha256 i = inner, o = outer;
    i.update(data, len);
    auto d = i.digest();
    o.update(d.data(), d.size());
    return o.digest();
  };
  std::string first(salt);
  first += {'\0', '\0', '\0', '\1'};
  auto u = mac(first.data(), first.size());
  auto out = u;
  for (int n = 1; n < iterations; ++n) {
    u = mac(u.data(), u.size());
    for (size_t b = 0; b < out.size(); ++b) out[b] ^= u[b];
  }
  return as_string(out);
}

std::string chacha20(std::string_view key, std::string_view nonce, uint32_t counter, std::string_view data) {
  if (key.size() != 32 || nonce.size() != 12) throw std::invalid_argument("chacha20: bad key or nonce size");
  const auto* k = reinterpret_cast<const uint8_t*>(key.data());
  const auto* n = reinterpret_cast<const uint8_t*>(nonce.data());
  std::string out(data);
  for (size_t off = 0; off < data.size(); off += 64, counter++) {
    uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
    for (int i = 0; i < 8; i++) s[4 + i] = le32(k + 4 * i);
    s[12] = counter;
    for (int i = 0; i < 3; i++) s[13 + i] = le32(n + 4 * i);
    uint32_t x[16];
    std::memcpy(x, s, sizeof x);
    for (int r = 0; r < 10; r++) {
      quarter(x, 0, 4, 8, 12), quarter(x, 1, 5, 9, 13), quarter(x, 2, 6, 10, 14), quarter(x, 3, 7, 11, 15);
      quarter(x, 0, 5, 10, 15), quarter(x, 1, 6, 11, 12), quarter(x, 2, 7, 8, 13), quarter(x, 3, 4, 9, 14);
    }
    uint8_t block[64];
    for (int i = 0; i < 16; i++) {
      uint32_t v = x[i] + s[i];
      for (int j = 0; j < 4; j++) block[i * 4 + j] = uint8_t(v >> (8 * j));
    }
    for (size_t i = 0; i < 64 && off + i < data.size(); i++) out[off + i] = static_cast<char>(out[off + i] ^ block[i]);
  }
  return out;
}

std::string base64_encode(std::string_view in) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    uint32_t v = uint8_t(in[i]) << 16 | uint8_t(in[i + 1]) << 8 | uint8_t(in[i + 2]);
    out += {t[v >> 18], t[(v >> 12) & 63], t[(v >> 6) & 63], t[v & 63]};
  }
  if (i + 1 == in.size()) {
    uint32_t v = uint8_t(in[i]) << 16;
    out += {t[v >> 18], t[(v >> 12) & 63], '=', '='};
  } else if (i + 2 == in.size()) {
    uint32_t v = uint8_t(in[i]) << 16 | uint8_t(in[i + 1]) << 8;
    out += {t[v >> 18], t[(v >> 12) & 63], t[(v >> 6) & 63], '='};
  }
  return out;
}

std::string base64_decode(std::string_view in) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  std::string out;
  uint32_t buf = 0;
  int bits = 0;
  for (char c : in) {
    if (c == '=') break;
    int v = val(c);
    if (v < 0) throw std::runtime_error("bad base64");
    buf = (buf << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += static_cast<char>((buf >> bits) & 0xff);
    }
  }
  return out;
}

bool is_sealed(std::string_view v) { return v.substr(0, kPrefix.size()) == kPrefix; }

std::string seal(std::string_view plaintext, const fs::path& dir) {
  std::string master = master_key(dir, true);
  std::string enc_key = as_string(hmac_sha256(master, "synapse-enc"));
  std::string mac_key = as_string(hmac_sha256(master, "synapse-mac"));
  std::string nonce = random_bytes(12);
  std::string body = nonce + chacha20(enc_key, nonce, 1, plaintext);
  return std::string(kPrefix) + base64_encode(body + as_string(hmac_sha256(mac_key, body)));
}

std::string open(std::string_view sealed, const fs::path& dir) {
  if (!is_sealed(sealed)) throw std::runtime_error("not an encrypted value");
  std::string raw = base64_decode(sealed.substr(kPrefix.size()));
  if (raw.size() < 12 + 32) throw std::runtime_error("encrypted value is too short");
  std::string master = master_key(dir, false);
  std::string enc_key = as_string(hmac_sha256(master, "synapse-enc"));
  std::string mac_key = as_string(hmac_sha256(master, "synapse-mac"));
  std::string body = raw.substr(0, raw.size() - 32);
  if (!equal(as_string(hmac_sha256(mac_key, body)), raw.substr(raw.size() - 32)))
    throw std::runtime_error("encrypted value does not match secret.key");
  return chacha20(enc_key, body.substr(0, 12), 1, std::string_view(body).substr(12));
}

}  // namespace secrets
