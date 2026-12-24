#include "gzip.hpp"

#include <cstdint>
#include <miniz/miniz.h>

std::string gzip(std::string_view data) {
  std::string out("\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
  const auto add = [](const void* buf, int len, void* to) -> mz_bool {
    static_cast<std::string*>(to)->append(static_cast<const char*>(buf), static_cast<size_t>(len));
    return MZ_TRUE;
  };
  const auto flags = static_cast<int>(tdefl_create_comp_flags_from_zip_params(2, -MZ_DEFAULT_WINDOW_BITS, MZ_DEFAULT_STRATEGY));
  if (!tdefl_compress_mem_to_output(data.data(), data.size(), add, &out, flags)) return "";
  const auto number = [&](uint64_t n) {
    for (int i = 0; i < 4; ++i) out += static_cast<char>(n >> (8 * i) & 0xff);
  };
  number(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(data.data()), data.size()));
  number(data.size());
  return out;
}
