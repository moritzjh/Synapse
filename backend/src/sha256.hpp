#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// SHA-256 (FIPS 180-4), used to check downloaded updates against the digest
// GitHub publishes for every release asset.
class Sha256 {
 public:
  Sha256();
  void update(const void* data, size_t len);
  std::array<uint8_t, 32> digest();  // finishes the hash
  std::string hex();                 // finishes the hash

  static std::string of(std::string_view data);
  // Empty string if the file cannot be read.
  static std::string of_file(const std::filesystem::path& file);

 private:
  void block(const uint8_t* p);
  uint32_t h_[8];
  uint8_t buf_[64];
  size_t used_ = 0;
  uint64_t total_ = 0;
};
