#include "fields.hpp"

#include <cstdio>
#include <filesystem>
#include <iostream>

#include "settings.hpp"

using json = nlohmann::json;

namespace fields {

void bad(const std::string& why) { throw ServiceError(400, why); }

std::string text(const json& j, const char* key, size_t max) {
  const auto it = j.find(key);
  if (it == j.end() || it->is_null()) return "";
  if (!it->is_string()) bad(std::string(key) + " must be a string");
  std::string s = it->get<std::string>();
  if (s.size() > max) bad(std::string(key) + " is too long");
  std::erase(s, '\0');
  return s;
}

int64_t integer(const json& j, const char* key, int64_t fallback) {
  const auto it = j.find(key);
  if (it == j.end() || it->is_null()) return fallback;
  if (!it->is_number_integer()) bad(std::string(key) + " must be a whole number");
  return it->get<int64_t>();
}

std::string day(const json& j, const char* key) {
  const std::string s = text(j, key, 20);
  if (s.empty()) return s;
  int y = 0, m = 0, d = 0;
  char rest = 0;
  static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (s.size() != 10 || s[4] != '-' || s[7] != '-' || std::sscanf(s.c_str(), "%4d-%2d-%2d%c", &y, &m, &d, &rest) != 3 || y < 1 || m < 1 || m > 12 || d < 1)
    bad(std::string(key) + " must be a date (YYYY-MM-DD)");
  const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  if (d > kDays[m - 1] + (m == 2 && leap ? 1 : 0)) bad(std::string(key) + " is not a day of the calendar");
  return s;
}

std::string trimmed(const std::string& s) {
  const size_t b = s.find_first_not_of(" \t\r\n");
  return b == std::string::npos ? "" : s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

bool blank(const std::string& s) { return trimmed(s).empty(); }

std::string shortened(const std::string& s, size_t max) {
  if (s.size() <= max) return s;
  while (max > 0 && (static_cast<unsigned char>(s[max]) & 0xC0) == 0x80) --max;
  return s.substr(0, max);
}

std::unique_ptr<Db> open_db(const std::string& path, const char* schema) {
  auto open = [&] {
    auto db = std::make_unique<Db>(path);
    db->exec(schema);
    return db;
  };
  try {
    return open();
  } catch (const std::exception& e) {
    std::cerr << path << " cannot be read, kept as .damaged: " << e.what() << "\n";
    std::error_code ec;
    std::filesystem::rename(paths::from(path), paths::from(path + ".damaged"), ec);
    for (const char* end : {"-wal", "-shm"}) std::filesystem::remove(paths::from(path + end), ec);
    return open();
  }
}

}  // namespace fields
