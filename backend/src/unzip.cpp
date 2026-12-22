#include "unzip.hpp"

#include <array>
#include <stdexcept>
#include <vector>

namespace {

[[noreturn]] void damaged() { throw std::runtime_error("damaged archive"); }

uint32_t number(const std::string& s, size_t at, int bytes) {
  if (at + static_cast<size_t>(bytes) > s.size()) damaged();
  uint32_t v = 0;
  for (int i = 0; i < bytes; ++i) v |= static_cast<uint32_t>(static_cast<unsigned char>(s[at + static_cast<size_t>(i)])) << (8 * i);
  return v;
}

// Canonical Huffman code: how many codes there are per length, and the symbols in order (RFC 1951, 3.2.2).
struct Huffman {
  std::array<uint16_t, 16> count{};
  std::vector<uint16_t> symbols;

  explicit Huffman(const std::vector<uint8_t>& lengths) : symbols(lengths.size()) {
    for (uint8_t l : lengths) ++count[l];
    count[0] = 0;
    int left = 1;
    for (int l = 1; l < 16; ++l) {
      left = left * 2 - count[static_cast<size_t>(l)];
      if (left < 0) damaged();
    }
    std::array<uint16_t, 16> at{};
    for (size_t l = 1; l < 15; ++l) at[l + 1] = static_cast<uint16_t>(at[l] + count[l]);
    for (size_t s = 0; s < lengths.size(); ++s)
      if (lengths[s]) symbols[at[lengths[s]]++] = static_cast<uint16_t>(s);
  }
};

class Inflate {
 public:
  Inflate(const std::string& in, size_t from, size_t size, size_t out_size) : in_(in), pos_(from), end_(from + size), max_(out_size) {
    if (end_ > in.size() || end_ < from) damaged();
    out_.reserve(out_size);
  }

  std::string run() {
    bool last = false;
    while (!last) {
      last = bits(1) != 0;
      switch (bits(2)) {
        case 0: stored(); break;
        case 1: fixed(); break;
        case 2: dynamic(); break;
        default: damaged();
      }
    }
    if (out_.size() != max_) damaged();
    return std::move(out_);
  }

 private:
  uint32_t bits(int n) {
    while (have_ < n) {
      if (pos_ >= end_) damaged();
      buffer_ |= static_cast<uint32_t>(static_cast<unsigned char>(in_[pos_++])) << have_;
      have_ += 8;
    }
    const uint32_t v = buffer_ & ((1u << n) - 1);
    buffer_ >>= n;
    have_ -= n;
    return v;
  }

  int symbol(const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (size_t l = 1; l < 16; ++l) {
      code |= static_cast<int>(bits(1));
      const int count = h.count[l];
      if (code - count < first) return h.symbols[static_cast<size_t>(index + code - first)];
      index += count;
      first = (first + count) << 1;
      code <<= 1;
    }
    damaged();
  }

  void room(size_t n) const {
    if (n > max_ - out_.size()) damaged();
  }

  void stored() {
    buffer_ = 0, have_ = 0;  // starts at a full byte
    const uint32_t len = number(in_, pos_, 2), inverse = number(in_, pos_ + 2, 2);
    pos_ += 4;
    if (len != (~inverse & 0xFFFF) || pos_ + len > end_) damaged();
    room(len);
    out_.append(in_, pos_, len);
    pos_ += len;
  }

  void fixed() {
    std::vector<uint8_t> l(288, 8);
    for (size_t i = 144; i < 256; ++i) l[i] = 9;
    for (size_t i = 256; i < 280; ++i) l[i] = 7;
    codes(Huffman(l), Huffman(std::vector<uint8_t>(30, 5)));
  }

  void dynamic() {
    static constexpr uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const size_t literals = bits(5) + 257, distances = bits(5) + 1, lengths = bits(4) + 4;
    std::vector<uint8_t> l(19, 0);
    for (size_t i = 0; i < lengths; ++i) l[order[i]] = static_cast<uint8_t>(bits(3));
    const Huffman code(l);
    l.clear();
    while (l.size() < literals + distances) {
      const int s = symbol(code);
      if (s < 16) {
        l.push_back(static_cast<uint8_t>(s));
        continue;
      }
      if (s == 16 && l.empty()) damaged();
      const uint8_t value = s == 16 ? l.back() : uint8_t{0};
      const size_t times = s == 16 ? 3 + bits(2) : s == 17 ? 3 + bits(3) : 11 + bits(7);
      l.insert(l.end(), times, value);
    }
    if (l.size() != literals + distances) damaged();
    const auto split = l.begin() + static_cast<std::ptrdiff_t>(literals);
    codes(Huffman({l.begin(), split}), Huffman({split, l.end()}));
  }

  void codes(const Huffman& literal, const Huffman& distance) {
    static constexpr uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
      const int s = symbol(literal);
      if (s < 256) {
        room(1);
        out_ += static_cast<char>(s);
        continue;
      }
      if (s == 256) return;
      if (s > 285) damaged();
      const size_t i = static_cast<size_t>(s) - 257;
      const size_t len = len_base[i] + bits(len_extra[i]);
      const int d = symbol(distance);
      if (d > 29) damaged();
      const size_t back = dist_base[d] + bits(dist_extra[d]);
      if (back > out_.size()) damaged();
      room(len);
      for (size_t k = 0; k < len; ++k) out_ += out_[out_.size() - back];
    }
  }

  const std::string& in_;
  size_t pos_, end_, max_;
  uint32_t buffer_ = 0;
  int have_ = 0;
  std::string out_;
};

}  // namespace

std::string unzip_entry(const std::string& zip, const std::string& name, size_t max_size) {
  // the directory at the end of the file; its own end is within the last 64 KB
  size_t end = zip.rfind(std::string("PK\5\6", 4));
  if (end == std::string::npos) damaged();
  size_t at = number(zip, end + 16, 4);
  for (uint32_t left = number(zip, end + 10, 2); left > 0; --left) {
    if (number(zip, at, 4) != 0x02014b50) damaged();
    const uint32_t method = number(zip, at + 10, 2), packed = number(zip, at + 20, 4), size = number(zip, at + 24, 4);
    const size_t name_len = number(zip, at + 28, 2), skip = number(zip, at + 30, 2) + size_t{number(zip, at + 32, 2)};
    if (zip.compare(at + 46, name_len, name) != 0) {
      at += 46 + name_len + skip;
      continue;
    }
    if (size > max_size) throw std::runtime_error("file in the archive is too large");
    const size_t local = number(zip, at + 42, 4);
    if (number(zip, local, 4) != 0x04034b50) damaged();
    const size_t data = local + 30 + number(zip, local + 26, 2) + number(zip, local + 28, 2);
    if (data + packed > zip.size()) damaged();
    if (method == 0) return zip.substr(data, size);
    if (method != 8) throw std::runtime_error("unknown compression");
    return Inflate(zip, data, packed, size).run();
  }
  throw std::runtime_error("not in the archive: " + name);
}
