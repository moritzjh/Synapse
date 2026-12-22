#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

// Encryption between two copies of Synapse: the Noise protocol (https://noiseprotocol.org/noise.html,
// revision 34) with X25519, ChaCha20-Poly1305 and BLAKE2b. Nothing here is our own invention: the
// messages are those of the specification (checked against its public test vectors) and the primitives
// come from Monocypher.
//
//   XX  pairing: neither side knows the other yet. Compared by the number shown on both screens.
//   IK  every later connection: both sides prove who they are, with fresh keys for each session.
//
// What the messages of Synapse look like is written down in docs/SYNC_DESIGN.md.
namespace noise {

// Something that did not decrypt, came in the wrong order or is malformed. Never says more than that.
struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct KeyPair {
  std::string secret, open;  // 32 bytes each
};
KeyPair new_key_pair();
KeyPair key_pair_of(const std::string& secret);

// One direction of a finished session. Every message has its number built in, so one that is repeated,
// left out or out of order does not decrypt.
class Cipher {
 public:
  Cipher() = default;
  ~Cipher();
  Cipher(const Cipher&) = default;
  Cipher& operator=(const Cipher&) = default;
  explicit Cipher(const std::string& key32) : key_(key32) {}
  bool has_key() const { return !key_.empty(); }
  std::string seal(std::string_view text, std::string_view ad = {});
  std::string open(std::string_view sealed, std::string_view ad = {});

 private:
  std::string key_;
  uint64_t n_ = 0;
};

// A whole request or answer: any length, cut into Noise messages of at most 64 KB. The first one tells how
// long the text is, so a cut-off one is noticed.
std::string seal_long(Cipher& c, std::string_view text);
std::string open_long(Cipher& c, std::string_view sealed, size_t max_size);

class Handshake {
 public:
  enum Pattern { XX, IK };
  // `remote`: public key of the other side, only for the one who starts an IK handshake.
  Handshake(Pattern pattern, bool initiator, std::string_view prologue, KeyPair own, const std::string& remote = "");
  ~Handshake();

  std::string write(std::string_view payload = {});
  std::string read(std::string_view message);  // returns the payload; throws Error
  bool done() const { return step_ == steps(); }

  const std::string& remote() const { return rs_; }  // public key of the other side, once known
  const std::string& hash() const { return h_; }     // the same on both sides only if nobody is in between
  Cipher sender() const { return initiator_ ? first_ : second_; }
  Cipher receiver() const { return initiator_ ? second_ : first_; }

  void set_ephemeral(KeyPair e) { e_ = std::move(e); }  // for the test vectors

 private:
  int steps() const { return pattern_ == XX ? 3 : 2; }
  std::string tokens() const;
  void mix_hash(std::string_view data);
  void mix_key(const std::string& secret, const std::string& open);
  std::string seal(std::string_view text);
  std::string open(std::string_view sealed);
  void dh(char token);
  void finish();

  Pattern pattern_;
  bool initiator_;
  int step_ = 0;
  KeyPair s_, e_;
  std::string rs_, re_, ck_, h_;
  Cipher cipher_, first_, second_;
};

std::string blake2b(std::string_view data);  // 64 bytes

}  // namespace noise
