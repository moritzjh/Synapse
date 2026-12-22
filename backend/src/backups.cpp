#include "backups.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>

#include "db.hpp"
#include "settings.hpp"
#include "sha256.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

fs::path with(const fs::path& p, const std::string& suffix) {
  fs::path out = p;
  out += suffix;
  return out;
}

enum class State { Good, Damaged, Unknown };

// Damaged only if SQLite says so: a file that is locked or may not be read is left alone.
State state_of(const fs::path& file) {
  sqlite3* db = nullptr;
  int rc = sqlite3_open_v2(paths::str(file).c_str(), &db, SQLITE_OPEN_READWRITE, nullptr);
  sqlite3_stmt* s = nullptr;
  std::string said;
  if (rc == SQLITE_OK) rc = sqlite3_prepare_v2(db, "PRAGMA quick_check(1)", -1, &s, nullptr);
  if (rc == SQLITE_OK && (rc = sqlite3_step(s)) == SQLITE_ROW)
    if (const auto* t = sqlite3_column_text(s, 0)) said = reinterpret_cast<const char*>(t);
  sqlite3_finalize(s);
  sqlite3_close(db);
  if (rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB) return State::Damaged;
  if (rc != SQLITE_ROW) return State::Unknown;
  return said == "ok" ? State::Good : State::Damaged;
}

// Copies to a new name first: a full disk or a crash never leaves half a database under the real one.
void put(const fs::path& from, const fs::path& to) {
  const fs::path tmp = with(to, ".new");
  fs::copy_file(from, tmp, fs::copy_options::overwrite_existing);
  // changes that belong to the old file must not be applied to the new one
  std::error_code ec;
  fs::remove(to, ec);
  fs::remove(with(to, "-wal"), ec);
  fs::remove(with(to, "-shm"), ec);
  fs::rename(tmp, to);
}

void write(const fs::path& file, const std::string& text) {
  std::ofstream(with(file, ".tmp"), std::ios::binary | std::ios::trunc) << text;
  fs::rename(with(file, ".tmp"), file);
}

std::string read(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

bool has_notes(const fs::path& vault) {
  std::error_code ec;
  for (fs::recursive_directory_iterator it(vault, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    if (paths::str(it->path().filename()).rfind(".", 0) == 0) {
      std::error_code e2;
      if (it->is_directory(e2)) it.disable_recursion_pending();
    } else if (it->path().extension() == ".md") {
      return true;
    }
  }
  return false;
}

uintmax_t size_of(const fs::path& dir) {
  uintmax_t sum = 0;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (const auto n = it->file_size(e2); !e2) sum += n;
  }
  return sum;
}

int64_t parse_time(const std::string& s) {
  if (s.empty() || s.size() > 15 || s.find_first_not_of("0123456789") != std::string::npos) return 0;
  return std::stoll(s);
}

}  // namespace

Backups::Backups(const fs::path& config_dir, fs::path db, fs::path vault)
    : dir_(config_dir / "backups" / Sha256::of(paths::str(fs::absolute(db).lexically_normal())).substr(0, 16)), db_(std::move(db)), vault_(std::move(vault)) {}

Backups::~Backups() {
  {
    std::lock_guard lock(stop_mu_);
    stop_ = true;
  }
  stop_cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

std::vector<fs::path> Backups::files() const {
  std::vector<fs::path> out = {db_};
  // not: .sources.db and .ocr.db, they are read from the PDFs again
  for (const char* part : {".chats.db", ".brain.db", ".wiki.db", ".shares.db"}) {
    fs::path p = db_;
    out.push_back(p.replace_extension(part));
  }
  return out;
}

std::vector<int64_t> Backups::times() const {
  std::vector<int64_t> out;
  std::error_code ec;
  for (fs::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (const int64_t t = parse_time(paths::str(it->path().filename())); t && it->is_directory(e2)) out.push_back(t);
  }
  // The clock was wrong once: a copy "from the future" must not pass for the newest one for years.
  const int64_t now = now_ms();
  std::sort(out.begin(), out.end(), [&](int64_t x, int64_t y) { return (x > now) != (y > now) ? y > now : x > y; });
  return out;
}

fs::path Backups::copy_of(int64_t time, const fs::path& file) const { return dir_ / std::to_string(time) / file.filename(); }

void Backups::before_open() {
  std::error_code ec;
  const fs::path wanted = dir_ / "restore";
  if (const int64_t t = parse_time(read(wanted)); t && fs::exists(copy_of(t, db_), ec)) {
    try {
      for (const auto& f : files())
        if (fs::exists(copy_of(t, f), ec)) put(copy_of(t, f), f);  // done again from the start if this is interrupted
      std::cout << "put back the copy of the database from " << t << "\n";
    } catch (const std::exception& e) {  // e.g. the disk is full: start with what is there instead of never again
      std::cerr << "could not put back the copy from " << t << ": " << e.what() << "\n";
    }
  }
  fs::remove(wanted, ec);

  for (const auto& f : files()) {
    const bool there = fs::exists(f, ec);
    if (ec || (there && state_of(f) != State::Damaged)) continue;
    // A database that is gone is only missed if its notes are still there; the small ones may never have existed.
    if (!there && (f != db_ || !has_notes(vault_))) continue;
    for (const int64_t t : times()) {
      const fs::path copy = copy_of(t, f);
      if (!fs::exists(copy, ec) || state_of(copy) != State::Good) continue;
      if (there) {
        const std::string aside = ".damaged-" + std::to_string(now_ms());
        fs::copy_file(f, with(f, aside), ec);
        if (ec) throw std::runtime_error("cannot keep the damaged database: " + ec.message());
        fs::copy_file(with(f, "-wal"), with(f, aside + "-wal"), ec);
      }
      put(copy, f);
      std::cerr << paths::str(f) << (there ? " was damaged" : " was missing") << ", put back the copy from " << t << "\n";
      if (f == db_) write(dir_ / "recovered", json{{"at", now_ms()}, {"from", t}}.dump());
      break;
    }
  }
}

void Backups::make() {
  std::lock_guard lock(mu_);
  fs::create_directories(dir_);
  std::error_code ec;
  fs::permissions(dir_, fs::perms::owner_all, ec);  // all notes are in there
  const auto before = times();
  int64_t t = now_ms();
  while (std::find(before.begin(), before.end(), t) != before.end()) t++;
  const fs::path tmp = dir_ / "unfinished";
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp);
  for (const auto& f : files()) {
    if (!fs::exists(f, ec)) continue;
    const fs::path copy = tmp / f.filename();
    {
      Db db(paths::str(f));
      Stmt(db, "VACUUM INTO ?").bind(1, paths::str(copy)).run();
    }
    if (f == db_) {
      // calculated again when they are missing, and more than half of the size
      Db db(paths::str(copy));
      db.exec("PRAGMA journal_mode=DELETE; DELETE FROM semantic_links; DELETE FROM card_embeddings; DELETE FROM embeddings; VACUUM;");
    }
    if (state_of(copy) != State::Good) throw std::runtime_error("the copy of " + paths::str(f.filename()) + " is not usable");
  }
  fs::rename(tmp, dir_ / std::to_string(t));
  prune();
}

std::vector<bool> Backups::keep(const std::vector<int64_t>& times) {
  std::vector<bool> out(times.size());
  std::set<int64_t> days, weeks;
  for (size_t i = 0; i < times.size(); i++) {
    const int64_t day = times[i] / kEvery, week = day / 7;
    const bool new_day = days.size() < 7 && days.insert(day).second;
    const bool new_week = weeks.size() < 5 && weeks.insert(week).second;
    out[i] = i < 2 || new_day || new_week;
  }
  return out;
}

bool Backups::due(const std::vector<int64_t>& times, int64_t now) {
  return std::none_of(times.begin(), times.end(), [&](int64_t t) { return t <= now && now - t < kEvery; });
}

void Backups::prune() {
  const auto all = times();
  const auto wanted = keep(all);
  uintmax_t bytes = 0;
  for (size_t i = 0; i < all.size(); i++) {
    const fs::path dir = dir_ / std::to_string(all[i]);
    bytes += wanted[i] ? size_of(dir) : 0;
    std::error_code ec;
    if (!wanted[i] || (i >= 2 && bytes > kMaxBytes)) fs::remove_all(dir, ec);
  }
}

json Backups::list() {
  std::lock_guard lock(mu_);
  json items = json::array();
  for (const int64_t t : times()) items.push_back({{"id", std::to_string(t)}, {"at", t}, {"bytes", size_of(dir_ / std::to_string(t))}});
  const json r = json::parse(read(dir_ / "recovered"), nullptr, false);
  return {{"items", items}, {"recovered", r.is_object() ? r : json(nullptr)}};
}

bool Backups::restore(const std::string& id) {
  const int64_t t = parse_time(id);
  std::error_code ec;
  // the place is written down before make(), which could remove the oldest copies
  if (!t || std::to_string(t) != id || state_of(copy_of(t, db_)) != State::Good) return false;
  const fs::path safe = dir_ / "chosen";
  fs::remove_all(safe, ec);
  fs::copy(dir_ / id, safe);
  make();
  if (!fs::exists(dir_ / id, ec)) fs::rename(safe, dir_ / id);
  fs::remove_all(safe, ec);
  write(dir_ / "restore", id);
  return true;
}

void Backups::start() {
  thread_ = std::thread([this] {
    std::unique_lock lock(stop_mu_);
    auto wait = std::chrono::seconds(60);  // the start has enough to do
    while (!stop_cv_.wait_for(lock, wait, [&] { return stop_; })) {
      lock.unlock();
      wait = std::chrono::minutes(10);
      try {
        if (due(times(), now_ms())) make();
      } catch (const std::exception& e) {
        std::cerr << "could not copy the database: " << e.what() << "\n";
        wait = std::chrono::hours(1);
      }
      lock.lock();
    }
  });
}
