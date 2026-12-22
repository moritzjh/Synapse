#pragma once

#include <json.hpp>
#include <memory>
#include <string>

#include "db.hpp"
#include "service.hpp"

// Reading the fields of a request; anything unexpected is a ServiceError 400.
namespace fields {

[[noreturn]] void bad(const std::string& why);

// An optional string of at most `max` bytes, without NUL.
std::string text(const nlohmann::json& j, const char* key, size_t max);
int64_t integer(const nlohmann::json& j, const char* key, int64_t fallback);
// "2026-12-21", or "" if it is not there.
std::string day(const nlohmann::json& j, const char* key);
bool blank(const std::string& s);
std::string trimmed(const std::string& s);
// At most `max` bytes, cut between characters.
std::string shortened(const std::string& s, size_t max);

// Opens a small database with things the user entered. A damaged file is kept as .damaged and a new one
// started, because the rest of the app must still work.
std::unique_ptr<Db> open_db(const std::string& path, const char* schema);

}  // namespace fields
