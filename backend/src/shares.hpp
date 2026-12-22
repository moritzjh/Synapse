#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <json.hpp>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "db.hpp"

// Notes published under a link on an own server. What is stored is the finished page (one HTML file, made
// by the same renderer as "save as a file"), not a reference to the note: whoever opens a link gets this
// page and nothing else can be asked for. Later changes to the note stay private until it is published again.
//
// The pages are in a database of their own (<database>.shares.db). A link works while links are switched
// on, the end date has not passed and the note is not deleted.
class Shares {
 public:
  Shares(const std::string& db_path, std::function<std::string(int64_t)> uid_of, std::function<int64_t(const std::string&)> id_of);

  bool enabled();  // off until somebody switches it on
  void set_enabled(bool on);

  // --- for the person who publishes; throw ServiceError ---
  nlohmann::json list();
  // {note_id, title, html, version, password?, expires_at?}. A note has one link: publishing it again
  // replaces the page behind it. Returns the entry of list().
  nlohmann::json publish(const nlohmann::json& body);
  // {password?, expires_at?}, null removes it.
  nlohmann::json update(int64_t id, const nlohmann::json& body);
  void remove(int64_t id);
  void follow_uid(const std::string& from, const std::string& to);  // device sync made one note of two

  // --- for visitors (public_page.cpp) ---
  static constexpr size_t kTokenSize = 48;  // hex digits, 192 random bits
  enum class Result { None, NeedsPassword, WrongPassword, TooManyTries, Ok };
  // `password` is null while the visitor has not entered one. `html` is only set with Ok.
  Result open(const std::string& token, const std::string* password, std::string& html);

 private:
  nlohmann::json entry(int64_t id);
  void set_options(int64_t id, const nlohmann::json& body);

  struct Tries {
    int failures = 0;
    std::chrono::steady_clock::time_point blocked_until{};
    std::string known;  // fast hash of the right password, so that only the first visitor waits for the slow one
  };
  std::function<std::string(int64_t)> uid_of_;
  std::function<int64_t(const std::string&)> id_of_;
  std::mutex mu_;
  Db db_;
  std::mutex password_mu_;  // one check at a time
  std::map<int64_t, Tries> tries_;
};
