#include "update_signature.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <sstream>

#include "monocypher/monocypher-ed25519.h"

namespace update_signature {
namespace {

// The public part of the maintainer's key, shown by scripts/sign-release.html when the key is made.
// The secret part never belongs into this repository or into GitHub's settings.
constexpr const char* kKeys[] = {"ec094618e8f0ab2091627d4a7b9dcad91976edc189ed42df36f9774741e2743a"};

template <size_t N>
std::optional<std::array<uint8_t, N>> from_hex(const std::string& s) {
  if (s.size() != 2 * N) return std::nullopt;
  std::array<uint8_t, N> out{};
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i];
    const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (v < 0) return std::nullopt;
    out[i / 2] = static_cast<uint8_t>(out[i / 2] << 4 | v);
  }
  return out;
}

// "0.4.0" and also "0.4.0-3-gabc" (a build between releases) → {0, 4, 0}
std::optional<std::array<int, 3>> numbers(const std::string& version) {
  std::array<int, 3> out{};
  size_t at = 0;
  for (size_t part = 0; part < 3; part++) {
    size_t digits = 0;
    for (; at < version.size() && version[at] >= '0' && version[at] <= '9'; at++, digits++) out[part] = out[part] * 10 + (version[at] - '0');
    if (digits == 0 || digits > 6) return std::nullopt;
    if (part < 2 && (at >= version.size() || version[at++] != '.')) return std::nullopt;
  }
  return out;
}

}  // namespace

std::vector<std::string> trusted_keys() {
  std::vector<std::string> out;
  for (const char* k : kKeys)
    if (*k) out.push_back(k);
  return out;
}

std::string check(const std::string& text, const std::string& file, const std::string& sha256, const std::string& current, const std::vector<std::string>& keys) {
  const std::string kLast = "\nsignature ";
  const size_t end = text.rfind(kLast);
  if (text.size() > 64 * 1024 || end == std::string::npos) return "signature";
  const std::string signed_part = text.substr(0, end + 1);
  std::string hex = text.substr(end + kLast.size());
  while (!hex.empty() && (hex.back() == '\n' || hex.back() == '\r')) hex.pop_back();
  const auto signature = from_hex<64>(hex);
  if (!signature) return "signature";
  bool valid = false;
  for (const auto& k : keys) {
    const auto key = from_hex<32>(k);
    if (key && crypto_ed25519_check(signature->data(), key->data(), reinterpret_cast<const uint8_t*>(signed_part.data()), signed_part.size()) == 0) valid = true;
  }
  if (!valid) return "signature";

  // From here on the text is what the maintainer wrote.
  std::istringstream lines(signed_part);
  std::string line, version;
  if (!std::getline(lines, line) || line != "synapse-release 1") return "signature";
  if (!std::getline(lines, line) || line.rfind("version ", 0) != 0) return "signature";
  version = line.substr(8);
  // An older version with a known hole is signed as well: only ever go forward.
  const auto next = numbers(version), now = numbers(current);
  if (!next || version.find_first_not_of("0123456789.") != std::string::npos) return "signature";
  if (now && *next <= *now) return "old";
  while (std::getline(lines, line))
    if (line == "file " + sha256 + " " + file) return "";
  return "checksum";
}

}  // namespace update_signature
