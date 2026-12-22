#include "shares.hpp"

#include <algorithm>

#include "access.hpp"
#include "secrets.hpp"
#include "service.hpp"
#include "sha256.hpp"

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

constexpr size_t kMaxHtml = 20 * 1024 * 1024;
constexpr int64_t kMaxPages = 1000;

std::string new_token() {
  static const char* d = "0123456789abcdef";
  std::string out;
  for (unsigned char c : secrets::random_bytes(Shares::kTokenSize / 2)) out += {d[c >> 4], d[c & 15]};
  return out;
}

}  // namespace

Shares::Shares(const std::string& db_path, std::function<std::string(int64_t)> uid_of, std::function<int64_t(const std::string&)> id_of)
    : uid_of_(std::move(uid_of)), id_of_(std::move(id_of)), db_(db_path) {
  // `token_hash` is what a visitor's link is looked up by, `token` is only there to show the link again
  db_.exec(
      "PRAGMA secure_delete = ON;"
      "CREATE TABLE IF NOT EXISTS options(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
      "CREATE TABLE IF NOT EXISTS pages(id INTEGER PRIMARY KEY AUTOINCREMENT, note_uid TEXT NOT NULL UNIQUE, token TEXT NOT NULL,"
      " token_hash TEXT NOT NULL UNIQUE, title TEXT NOT NULL, html TEXT NOT NULL, version INTEGER NOT NULL, created_at INTEGER NOT NULL,"
      " updated_at INTEGER NOT NULL, password TEXT NOT NULL DEFAULT '', expires_at INTEGER NOT NULL DEFAULT 0);");
}

bool Shares::enabled() {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT value FROM options WHERE key = 'enabled'");
  return s.step() && s.col_text(0) == "1";
}

void Shares::set_enabled(bool on) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "INSERT INTO options(key, value) VALUES('enabled', ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
  s.bind(1, std::string_view(on ? "1" : "0")).run();
}

json Shares::list() {
  json out = json::array();
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT id, note_uid, token, title, version, created_at, updated_at, password <> '', expires_at, length(CAST(html AS BLOB)) FROM pages ORDER BY updated_at DESC, id DESC");
  while (s.step()) {
    const int64_t note = id_of_(s.col_text(1)), until = s.col_int(8);
    out.push_back({{"id", s.col_int(0)},
                   {"note_id", note ? json(note) : json(nullptr)},  // null: in the trash, the link is off
                   {"path", "/p/" + s.col_text(2)},
                   {"title", s.col_text(3)},
                   {"version", s.col_int(4)},
                   {"created_at", s.col_int(5)},
                   {"updated_at", s.col_int(6)},
                   {"password", s.col_int(7) != 0},
                   {"expires_at", until ? json(until) : json(nullptr)},
                   {"expired", until != 0 && until <= now_ms()},
                   {"size", s.col_int(9)}});
  }
  return out;
}

json Shares::entry(int64_t id) {
  for (auto& e : list())
    if (e["id"] == id) return e;
  throw ServiceError(404, "this page is not shared");
}

// Checks everything before it writes anything.
void Shares::set_options(int64_t id, const json& body) {
  std::string password;
  int64_t until = 0;
  if (body.contains("password") && !body["password"].is_null()) {
    if (!body["password"].is_string()) throw ServiceError(400, "password must be a string");
    password = body["password"].get<std::string>();
    if (password.size() < 6 || password.size() > 200) throw ServiceError(400, "the password needs 6 to 200 characters");
  }
  if (body.contains("expires_at") && !body["expires_at"].is_null()) {
    if (!body["expires_at"].is_number_integer()) throw ServiceError(400, "expires_at must be a time in milliseconds");
    until = body["expires_at"].get<int64_t>();
    if (until <= now_ms()) throw ServiceError(400, "the end date has passed");
  }
  if (!id) return;
  if (body.contains("password")) {
    const std::string hash = password.empty() ? "" : Access::password_hash(password);
    {
      std::lock_guard lock(mu_);
      Stmt s(db_, "UPDATE pages SET password = ? WHERE id = ?");
      s.bind(1, hash).bind(2, id).run();
    }
    std::lock_guard lock(password_mu_);
    tries_.erase(id);
  }
  if (body.contains("expires_at")) {
    std::lock_guard lock(mu_);
    Stmt s(db_, "UPDATE pages SET expires_at = ? WHERE id = ?");
    s.bind(1, until).bind(2, id).run();
  }
}

json Shares::publish(const json& body) {
  if (!enabled()) throw ServiceError(409, "links are switched off");
  if (!body.contains("note_id") || !body["note_id"].is_number_integer()) throw ServiceError(400, "note_id must be a number");
  for (const char* k : {"title", "html"})
    if (!body.contains(k) || !body[k].is_string()) throw ServiceError(400, std::string(k) + " must be a string");
  if (!body.contains("version") || !body["version"].is_number_integer()) throw ServiceError(400, "version must be a number");
  const std::string uid = uid_of_(body["note_id"].get<int64_t>());
  if (uid.empty()) throw ServiceError(404, "note not found");
  const std::string title = body["title"].get<std::string>().substr(0, 1000), html = body["html"].get<std::string>();
  if (html.size() > kMaxHtml) throw ServiceError(413, "the page is too large");
  if (html.rfind("<!doctype html>", 0) != 0) throw ServiceError(400, "html must be a whole page");
  set_options(0, body);

  int64_t id = 0;
  bool is_new = false;
  {
    std::lock_guard lock(mu_);
    Stmt find(db_, "SELECT id FROM pages WHERE note_uid = ?");
    if (find.bind(1, uid).step()) id = find.col_int(0);
  }
  if (!id) {
    // Protected from its first moment: the page is only put in once the password and the end date are there.
    std::lock_guard lock(mu_);
    Stmt count(db_, "SELECT COUNT(*) FROM pages");
    if (count.step() && count.col_int(0) >= kMaxPages) throw ServiceError(409, "too many shared pages");
    const std::string token = new_token();
    Stmt s(db_, "INSERT INTO pages(note_uid, token, token_hash, title, html, version, created_at, updated_at) VALUES(?,?,?,'','',0,?,?)");
    s.bind(1, uid).bind(2, token).bind(3, Sha256::of(token)).bind(4, now_ms()).bind(5, now_ms()).run();
    id = db_.last_insert_id();
    is_new = true;
  }
  try {
    set_options(id, body);
    std::lock_guard lock(mu_);
    Stmt s(db_, "UPDATE pages SET title = ?, html = ?, version = ?, updated_at = ? WHERE id = ?");
    s.bind(1, title).bind(2, html).bind(3, body["version"].get<int64_t>()).bind(4, now_ms()).bind(5, id).run();
  } catch (...) {
    if (is_new) remove(id);
    throw;
  }
  return entry(id);
}

json Shares::update(int64_t id, const json& body) {
  entry(id);
  set_options(0, body);
  set_options(id, body);
  return entry(id);
}

void Shares::follow_uid(const std::string& from, const std::string& to) {
  std::lock_guard lock(mu_);
  Stmt(db_, "UPDATE OR IGNORE pages SET note_uid = ? WHERE note_uid = ?").bind(1, to).bind(2, from).run();
}

void Shares::remove(int64_t id) {
  {
    std::lock_guard lock(mu_);
    Stmt s(db_, "DELETE FROM pages WHERE id = ?");
    s.bind(1, id).run();
    if (sqlite3_changes(db_.handle()) == 0) throw ServiceError(404, "this page is not shared");
    db_.exec("PRAGMA wal_checkpoint(TRUNCATE)");  // no copy of the page stays behind on the disk
  }
  std::lock_guard lock(password_mu_);
  tries_.erase(id);
}

Shares::Result Shares::open(const std::string& token, const std::string* password, std::string& html) {
  if (token.size() != kTokenSize || !enabled()) return Result::None;
  int64_t id = 0;
  std::string hash, uid;
  auto load = [&](bool with_page) {
    std::lock_guard lock(mu_);
    // looked up by a hash: how long it takes says nothing about the links there are
    Stmt s(db_, with_page ? "SELECT id, password, note_uid, html FROM pages WHERE token_hash = ? AND html <> '' AND (expires_at = 0 OR expires_at > ?)"
                          : "SELECT id, password, note_uid FROM pages WHERE token_hash = ? AND html <> '' AND (expires_at = 0 OR expires_at > ?)");
    if (!s.bind(1, Sha256::of(token)).bind(2, now_ms()).step()) return false;
    id = s.col_int(0);
    hash = s.col_text(1);
    uid = s.col_text(2);
    if (with_page) html = s.col_text(3);
    return true;
  };
  if (!load(false) || !id_of_(uid)) return Result::None;
  if (!hash.empty()) {
    if (!password) return Result::NeedsPassword;
    std::lock_guard lock(password_mu_);
    Tries& t = tries_[id];
    if (Clock::now() < t.blocked_until) return Result::TooManyTries;
    const std::string quick = Sha256::of(hash + *password);
    if (password->size() > 200 || (t.known != quick && !Access::password_matches(hash, *password))) {
      // five free attempts, then 2, 4, 8 … up to 64 seconds between them
      if (++t.failures >= 5) t.blocked_until = Clock::now() + std::chrono::seconds(1 << std::min(6, t.failures - 4));
      return Result::WrongPassword;
    }
    t.known = quick;
    t.failures = 0;
  }
  const std::string checked = hash;
  // the password may have been changed in the meantime
  return load(true) && hash == checked ? Result::Ok : Result::None;
}
