#include "sync_noise.hpp"

#include <algorithm>
#include <cstring>

#include "secrets.hpp"

extern "C" {
#include <monocypher/monocypher.h>
}

namespace noise {
namespace {

constexpr size_t kKey = 32, kTag = 16, kHash = 64, kBlock = 128, kMaxMessage = 65535;

const uint8_t* in(std::string_view s) { return reinterpret_cast<const uint8_t*>(s.data()); }
uint8_t* out(std::string& s) { return reinterpret_cast<uint8_t*>(s.data()); }

void wipe(std::string& s) {
  if (!s.empty()) crypto_wipe(s.data(), s.size());
}

std::string hmac(std::string_view key, std::string_view data) {
  std::string pad(kBlock, '\0');
  std::copy(key.begin(), key.end(), pad.begin());  // keys here are 64 bytes at most
  std::string inner = pad, outer = pad;
  for (auto& c : inner) c = static_cast<char>(c ^ 0x36);
  for (auto& c : outer) c = static_cast<char>(c ^ 0x5c);
  inner += data;
  outer += blake2b(inner);
  std::string result = blake2b(outer);
  wipe(pad), wipe(inner), wipe(outer);
  return result;
}

// HKDF with two outputs, as the specification defines it
std::pair<std::string, std::string> hkdf(const std::string& ck, std::string_view input) {
  std::string temp = hmac(ck, input);
  std::string a = hmac(temp, std::string(1, '\1'));
  std::string b = hmac(temp, a + '\2');
  wipe(temp);
  return {a, b};
}

}  // namespace

std::string blake2b(std::string_view data) {
  std::string h(kHash, '\0');
  crypto_blake2b(out(h), kHash, in(data), data.size());
  return h;
}

KeyPair key_pair_of(const std::string& secret) {
  if (secret.size() != kKey) throw Error("wrong key");
  KeyPair k{secret, std::string(kKey, '\0')};
  crypto_x25519_public_key(out(k.open), in(k.secret));
  return k;
}

KeyPair new_key_pair() { return key_pair_of(secrets::random_bytes(kKey)); }

// ---- one direction ---------------------------------------------------------------

Cipher::~Cipher() { wipe(key_); }

namespace {
crypto_aead_ctx context(const std::string& key, uint64_t n) {
  uint8_t nonce[12] = {};
  for (int i = 0; i < 8; ++i) nonce[4 + i] = static_cast<uint8_t>(n >> (8 * i));
  crypto_aead_ctx ctx;
  crypto_aead_init_ietf(&ctx, in(key), nonce);
  return ctx;
}
}  // namespace

std::string Cipher::seal(std::string_view text, std::string_view ad) {
  if (!has_key() || n_ == UINT64_MAX) throw Error("no key");
  std::string sealed(text.size() + kTag, '\0');
  auto ctx = context(key_, n_);
  crypto_aead_write(&ctx, out(sealed), out(sealed) + text.size(), in(ad), ad.size(), in(text), text.size());
  crypto_wipe(&ctx, sizeof ctx);
  ++n_;
  return sealed;
}

std::string Cipher::open(std::string_view sealed, std::string_view ad) {
  if (!has_key() || n_ == UINT64_MAX || sealed.size() < kTag) throw Error("damaged message");
  const size_t size = sealed.size() - kTag;
  std::string text(size, '\0');
  auto ctx = context(key_, n_);
  const int bad = crypto_aead_read(&ctx, out(text), in(sealed) + size, in(ad), ad.size(), in(sealed), size);
  crypto_wipe(&ctx, sizeof ctx);
  if (bad) throw Error("damaged message");
  ++n_;
  return text;
}

std::string seal_long(Cipher& c, std::string_view text) {
  constexpr size_t kPart = kMaxMessage - kTag;
  std::string head(8, '\0');
  for (int i = 0; i < 8; ++i) head[i] = static_cast<char>(static_cast<uint64_t>(text.size()) >> (8 * i));
  std::string sealed;
  sealed.reserve(text.size() + (text.size() / kPart + 2) * kTag + head.size());
  sealed += c.seal(head);
  for (size_t at = 0; at < text.size(); at += kPart) sealed += c.seal(text.substr(at, kPart));
  return sealed;
}

std::string open_long(Cipher& c, std::string_view sealed, size_t max_size) {
  constexpr size_t kPart = kMaxMessage - kTag, kHead = 8 + kTag;
  if (sealed.size() < kHead) throw Error("damaged message");
  const std::string head = c.open(sealed.substr(0, kHead));
  uint64_t size = 0;
  for (int i = 0; i < 8; ++i) size |= static_cast<uint64_t>(static_cast<unsigned char>(head[i])) << (8 * i);
  sealed.remove_prefix(kHead);
  if (size > max_size || sealed.size() != size + (size + kPart - 1) / kPart * kTag) throw Error("damaged message");
  std::string text;
  text.reserve(size);
  while (!sealed.empty()) {
    const size_t n = std::min(sealed.size(), kMaxMessage);
    text += c.open(sealed.substr(0, n));
    sealed.remove_prefix(n);
  }
  return text;
}

// ---- handshake -----------------------------------------------------------------------

Handshake::Handshake(Pattern pattern, bool initiator, std::string_view prologue, KeyPair own, const std::string& remote)
    : pattern_(pattern), initiator_(initiator), s_(std::move(own)), rs_(remote) {
  const std::string name = pattern == XX ? "Noise_XX_25519_ChaChaPoly_BLAKE2b" : "Noise_IK_25519_ChaChaPoly_BLAKE2b";
  h_ = name + std::string(kHash - name.size(), '\0');
  ck_ = h_;
  mix_hash(prologue);
  if (pattern == IK) {  // the responder's key is known beforehand
    if (initiator && rs_.size() != kKey) throw Error("wrong key");
    mix_hash(initiator ? rs_ : s_.open);
  }
}

Handshake::~Handshake() { wipe(s_.secret), wipe(e_.secret), wipe(ck_); }

// What the next message consists of: e and s are keys, the capitals are key agreements
// (E = ee, S = es, T = se, U = ss).
std::string Handshake::tokens() const {
  static const char* xx[] = {"e", "eEsS", "sT"};
  static const char* ik[] = {"eSsU", "eET"};
  if (step_ >= steps()) throw Error("handshake is over");
  return pattern_ == XX ? xx[step_] : ik[step_];
}

void Handshake::mix_hash(std::string_view data) { h_ = blake2b(h_ + std::string(data)); }

void Handshake::mix_key(const std::string& secret, const std::string& open) {
  if (secret.size() != kKey || open.size() != kKey) throw Error("wrong key");
  std::string shared(kKey, '\0');
  crypto_x25519(out(shared), in(secret), in(open));
  static const uint8_t zero[kKey] = {};
  if (crypto_verify32(in(shared), zero) == 0) throw Error("wrong key");  // a public key chosen to make the result known
  auto [ck, key] = hkdf(ck_, shared);
  wipe(shared);
  ck_ = ck;
  cipher_ = Cipher(key.substr(0, kKey));
}

std::string Handshake::seal(std::string_view text) {
  std::string sealed = cipher_.has_key() ? cipher_.seal(text, h_) : std::string(text);
  mix_hash(sealed);
  return sealed;
}

std::string Handshake::open(std::string_view sealed) {
  std::string text = cipher_.has_key() ? cipher_.open(sealed, h_) : std::string(sealed);
  mix_hash(sealed);
  return text;
}

void Handshake::dh(char token) {
  switch (token) {
    case 'E': return mix_key(e_.secret, re_);
    case 'S': return initiator_ ? mix_key(e_.secret, rs_) : mix_key(s_.secret, re_);
    case 'T': return initiator_ ? mix_key(s_.secret, re_) : mix_key(e_.secret, rs_);
    case 'U': return mix_key(s_.secret, rs_);
  }
}

void Handshake::finish() {
  if (++step_ < steps()) return;
  auto [a, b] = hkdf(ck_, "");
  first_ = Cipher(a.substr(0, kKey));
  second_ = Cipher(b.substr(0, kKey));
  wipe(e_.secret), wipe(ck_), wipe(a), wipe(b);
}

std::string Handshake::write(std::string_view payload) {
  if ((step_ % 2 == 0) != initiator_) throw Error("not our turn");
  std::string message;
  for (char t : tokens()) {
    if (t == 'e') {
      if (e_.secret.empty()) e_ = new_key_pair();
      message += e_.open;
      mix_hash(e_.open);
    } else if (t == 's') {
      message += seal(s_.open);
    } else {
      dh(t);
    }
  }
  message += seal(payload);
  finish();
  return message;
}

std::string Handshake::read(std::string_view message) {
  if ((step_ % 2 == 0) == initiator_) throw Error("not our turn");
  if (message.size() > kMaxMessage) throw Error("damaged message");
  auto take = [&](size_t n) {
    if (message.size() < n) throw Error("damaged message");
    const auto part = message.substr(0, n);
    message.remove_prefix(n);
    return part;
  };
  for (char t : tokens()) {
    if (t == 'e') {
      re_ = take(kKey);
      mix_hash(re_);
    } else if (t == 's') {
      rs_ = open(take(kKey + (cipher_.has_key() ? kTag : 0)));
    } else {
      dh(t);
    }
  }
  std::string payload = open(message);
  finish();
  return payload;
}

}  // namespace noise
