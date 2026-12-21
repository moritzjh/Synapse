#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// Secrets in settings.json (the AI key) are stored encrypted, never as plain text:
//
//   "enc:v1:" + base64(nonce[12] | ciphertext | hmac[32])
//
// ChaCha20 (RFC 8439) encrypts, HMAC-SHA256 authenticates (encrypt-then-MAC).
// The 32-byte master key lives next to the settings in `secret.key` (0600);
// on Windows it is additionally wrapped with DPAPI, so it only opens for the
// same Windows user. A copied, shared or synced settings.json alone reveals
// nothing.
namespace secrets {

bool is_sealed(std::string_view value);
std::string seal(std::string_view plaintext, const std::filesystem::path& config_dir);
// Throws std::runtime_error if the value was tampered with or the key is missing.
std::string open(std::string_view sealed, const std::filesystem::path& config_dir);

// 32 bytes for one purpose, derived from the master key. Throws if there is none and !create.
std::string derive(std::string_view purpose, const std::filesystem::path& config_dir, bool create);
std::string random_bytes(size_t n);
bool equal(std::string_view a, std::string_view b);  // takes the same time wherever they differ
std::string pbkdf2_sha256(std::string_view password, std::string_view salt, int iterations);  // 32 bytes

// Building blocks, exposed for tests.
std::array<uint8_t, 32> hmac_sha256(std::string_view key, std::string_view data);
std::string chacha20(std::string_view key32, std::string_view nonce12, uint32_t counter, std::string_view data);
std::string base64_encode(std::string_view data);
std::string base64_decode(std::string_view text);

}  // namespace secrets
