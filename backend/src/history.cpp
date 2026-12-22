#include "portable.hpp"
#include "history.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <ctime>
#include <set>

#include "sha256.hpp"

using json = nlohmann::json;

namespace {

constexpr int64_t kDay = 86'400'000;

// ---- chunks -------------------------------------------------------------------
// The text is cut where a rolling hash over the last bytes matches a pattern, so an insertion only
// changes the chunks around it and all others are found again.

constexpr size_t kMinChunk = 512, kMaxChunk = 8192;
constexpr uint64_t kCutMask = 0xffe0000000000000ull;  // 11 bits: about 2 KB on average

constexpr std::array<uint64_t, 256> gear_table() {
  std::array<uint64_t, 256> t{};
  uint64_t x = 0x53796e61707365ull;
  for (auto& v : t) {  // splitmix64
    uint64_t z = (x += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    v = z ^ (z >> 31);
  }
  return t;
}
constexpr auto kGear = gear_table();

size_t chunk_length(const char* p, size_t n) {
  if (n <= kMinChunk) return n;
  const size_t end = std::min(n, kMaxChunk);
  uint64_t h = 0;
  for (size_t i = kMinChunk - 64; i < end; ++i) {
    h = (h << 1) + kGear[static_cast<unsigned char>(p[i])];
    if (i >= kMinChunk && !(h & kCutMask)) return i + 1;
  }
  return end;
}

std::string text_hash(const std::string& title, const std::string& content) {
  std::string all = title;
  all += '\0';
  all += content;
  return Sha256::of(all);
}

// Chunk ids of a version, 8 bytes each (little-endian like every platform we build for).
std::string pack(const std::vector<int64_t>& ids) {
  std::string out(ids.size() * 8, '\0');
  if (!ids.empty()) std::memcpy(out.data(), ids.data(), out.size());
  return out;
}
std::vector<int64_t> unpack(const std::string& blob) {
  std::vector<int64_t> ids(blob.size() / 8);
  if (!ids.empty()) std::memcpy(ids.data(), blob.data(), ids.size() * 8);
  return ids;
}

// ---- what counts as a large deletion ------------------------------------------------

bool is_large(size_t lost, size_t of) { return lost >= 500 || (lost >= 100 && lost * 10 >= of * 3); }

// Bytes between the common beginning and the common end that are gone or were replaced.
size_t lost_bytes(const std::string& a, const std::string& b) {
  const size_t n = std::min(a.size(), b.size());
  size_t head = std::mismatch(a.begin(), a.begin() + n, b.begin()).first - a.begin();
  size_t tail = 0;
  while (tail < n - head && a[a.size() - 1 - tail] == b[b.size() - 1 - tail]) ++tail;
  return a.size() - head - tail;
}

// Pictures, drawings and tables hardly show up in the plain text.
int objects(const std::string& content) {
  int n = 0;
  for (const char* type : {"\"type\":\"image\"", "\"type\":\"mermaid\"", "\"type\":\"database\"", "\"type\":\"table\""})
    for (size_t p = content.find(type); p != std::string::npos; p = content.find(type, p + 1)) ++n;
  return n;
}

bool is_blank(const NoteText& n) {
  return n.text.find_first_not_of(" \t\r\n") == std::string::npos && objects(n.content) == 0;
}

int64_t local_day(int64_t ms) {
  std::time_t t = ms / 1000;
  std::tm tm{};
  localtime_r(&t, &tm);
  return (tm.tm_year + 1900) * 1000ll + tm.tm_yday;
}

// Placeholders may not be mixed with string building anywhere else: these are fixed texts.
constexpr const char* kSchema = R"sql(
  CREATE TABLE IF NOT EXISTS history_chunks (
    id   INTEGER PRIMARY KEY,
    hash TEXT NOT NULL UNIQUE,
    refs INTEGER NOT NULL,
    data BLOB NOT NULL
  );
  CREATE TABLE IF NOT EXISTS note_versions (
    id       INTEGER PRIMARY KEY AUTOINCREMENT,
    note_uid TEXT NOT NULL,
    at       INTEGER NOT NULL,  -- when this text was last changed
    taken_at INTEGER NOT NULL,  -- when it was kept
    reason   TEXT NOT NULL,
    title    TEXT NOT NULL,
    size     INTEGER NOT NULL,
    hash     TEXT NOT NULL,     -- of title and content: the same text on every device
    chunks   BLOB NOT NULL
  );
  CREATE INDEX IF NOT EXISTS note_versions_note ON note_versions(note_uid, at);

  CREATE TABLE IF NOT EXISTS deleted_notes (
    uid     TEXT PRIMARY KEY,
    note_id INTEGER NOT NULL,
    title   TEXT NOT NULL,
    path    TEXT NOT NULL,
    trash   TEXT NOT NULL,
    batch   TEXT NOT NULL,
    at      INTEGER NOT NULL,
    version INTEGER NOT NULL,
    extra   TEXT NOT NULL       -- {exams: [uid], explain: [[ts, score]]}
  );

  -- Schedule and answers of cards that were removed from a note (or deleted with it).
  CREATE TABLE IF NOT EXISTS card_memory (
    note_uid TEXT NOT NULL,
    key      TEXT NOT NULL,
    data     TEXT NOT NULL,
    PRIMARY KEY (note_uid, key)
  );

  -- What changed, in order. Only the latest entry of each thing is kept, always with a new and higher
  -- number: whoever has seen everything up to `seq` only has to ask for what comes after it.
  CREATE TABLE IF NOT EXISTS changes (
    seq  INTEGER PRIMARY KEY AUTOINCREMENT,
    kind TEXT NOT NULL,
    uid  TEXT NOT NULL,
    op   TEXT NOT NULL,
    at   INTEGER NOT NULL,
    data TEXT NOT NULL DEFAULT '',
    UNIQUE (kind, uid)
  );
)sql";

const std::string kNow = "CAST((julianday('now') - 2440587.5) * 86400000 AS INTEGER)";

// "INSERT OR REPLACE" would not be safe in a trigger: a conflict clause of the statement that fired
// it (INSERT OR IGNORE …) takes precedence.
std::string log_sql(const std::string& kind, const std::string& uid, const std::string& op) {
  return "DELETE FROM changes WHERE kind = '" + kind + "' AND uid = " + uid + "; INSERT INTO changes(kind, uid, op, at) VALUES ('" +
         kind + "', " + uid + ", '" + op + "', " + kNow + "); ";
}

std::string trigger(const std::string& name, const std::string& when, const std::string& body) {
  return "DROP TRIGGER IF EXISTS " + name + "; CREATE TRIGGER " + name + " " + when + " BEGIN " + body + "END; ";
}

bool has_column(Db& db, const std::string& table, const std::string& column) {
  Stmt s(db, "SELECT 1 FROM pragma_table_info(?) WHERE name = ?");
  s.bind(1, table).bind(2, column);
  return s.step();
}

}  // namespace

void History::migrate() {
  // Not tied to user_version: this only ever adds things and looks for itself what is missing.
  db_.exec("BEGIN IMMEDIATE");
  try {
    Stmt seen(db_, "SELECT 1 FROM sqlite_master WHERE name = 'changes'");
    const bool first = !seen.step();
    seen.reset();
    db_.exec(kSchema);

    for (const std::string table : {"notes", "exams"})
      if (!has_column(db_, table, "uid")) db_.exec(("ALTER TABLE " + table + " ADD COLUMN uid TEXT NOT NULL DEFAULT ''").c_str());

    std::string sql;
    // Index the text only when it changed (saving wrote it twice before).
    sql += trigger("notes_au", "AFTER UPDATE ON notes WHEN old.title IS NOT new.title OR old.text IS NOT new.text",
                   "INSERT INTO notes_fts(notes_fts, rowid, title, text) VALUES ('delete', old.id, old.title, old.text); "
                   "INSERT INTO notes_fts(rowid, title, text) VALUES (new.id, new.title, new.text); ");
    // A note or exam inserted without a uid gets one; setting it is logged by the update trigger.
    for (const std::string t : {"note", "exam"}) {
      const std::string table = t + "s", content = t == "note" ? "content" : "date", label = t == "note" ? "title" : "name";
      sql += trigger(t + "_uid", "AFTER INSERT ON " + table + " WHEN new.uid = ''",
                     "UPDATE " + table + " SET uid = lower(hex(randomblob(16))) WHERE id = new.id; ");
      sql += trigger(t + "_log_new", "AFTER INSERT ON " + table + " WHEN new.uid != ''", log_sql(t, "new.uid", "put"));
      sql += trigger(t + "_log_put",
                     "AFTER UPDATE ON " + table + " WHEN new.uid != '' AND (old." + label + " IS NOT new." + label + " OR old." + content +
                         " IS NOT new." + content + " OR old.uid != new.uid)",
                     log_sql(t, "new.uid", "put"));
      sql += trigger(t + "_log_delete", "AFTER DELETE ON " + table + " WHEN old.uid != ''", log_sql(t, "old.uid", "delete"));
    }
    // moved or renamed file
    sql += trigger("note_log_move", "AFTER UPDATE ON vault_files WHEN old.path != new.path",
                   log_sql("note", "(SELECT uid FROM notes WHERE id = new.note_id)", "put"));
    // notes of an exam; when the exam itself is being deleted there is nothing to log
    for (const std::string row : {"new", "old"})
      sql += trigger("exam_log_notes_" + row, std::string("AFTER ") + (row == "new" ? "INSERT" : "DELETE") + " ON exam_notes WHEN EXISTS (SELECT 1 FROM exams WHERE id = " + row + ".exam_id AND uid != '')",
                     log_sql("exam", "(SELECT uid FROM exams WHERE id = " + row + ".exam_id)", "put"));
    // a card is identified by its note and its key (kind + question)
    sql += trigger("card_log_review", "AFTER INSERT ON review_log",
                   log_sql("card", "(SELECT n.uid || '/' || c.key FROM cards c JOIN notes n ON n.id = c.note_id WHERE c.id = new.card_id)", "put"));
    sql += trigger("folder_meta_log_new", "AFTER INSERT ON folder_meta", log_sql("folder_meta", "new.path", "put"));
    sql += trigger("folder_meta_log_put", "AFTER UPDATE ON folder_meta",
                   log_sql("folder_meta", "old.path", "delete") + log_sql("folder_meta", "new.path", "put"));
    sql += trigger("folder_meta_log_delete", "AFTER DELETE ON folder_meta", log_sql("folder_meta", "old.path", "delete"));
    db_.exec(sql.c_str());

    // Also catches notes that an older Synapse added in between.
    db_.exec("UPDATE notes SET uid = lower(hex(randomblob(16))) WHERE uid = ''");
    db_.exec("UPDATE exams SET uid = lower(hex(randomblob(16))) WHERE uid = ''");
    db_.exec("CREATE UNIQUE INDEX IF NOT EXISTS notes_uid ON notes(uid) WHERE uid != ''");
    db_.exec("CREATE UNIQUE INDEX IF NOT EXISTS exams_uid ON exams(uid) WHERE uid != ''");
    if (first) {
      // Notes and exams are in the log through their new uid; add the rest of what is already there.
      db_.exec(("INSERT INTO changes(kind, uid, op, at) SELECT DISTINCT 'card', n.uid || '/' || c.key, 'put', " + kNow +
                " FROM review_log r JOIN cards c ON c.id = r.card_id JOIN notes n ON n.id = c.note_id").c_str());
      db_.exec(("INSERT INTO changes(kind, uid, op, at) SELECT 'folder_meta', path, 'put', " + kNow + " FROM folder_meta").c_str());
    }
    db_.exec("COMMIT");
  } catch (...) {
    db_.exec("ROLLBACK");
    throw;
  }
}

// ---- versions -------------------------------------------------------------------

void History::saved(const NoteText& old, const std::string& title, const std::string& content, const std::string& text,
                    const SaveInfo& info, int64_t now) {
  if (info.kept) *info.kept = 0;
  if (title == old.title && content == old.content) return;

  if (sessions_.size() > 16 && !sessions_.count(old.uid)) sessions_.clear();  // each holds a whole text
  Session& s = sessions_[old.uid];
  const bool new_source = std::string(info.why) != "edit" && s.why != info.why;
  s.why = info.why;
  if (s.longest.uid.empty() || old.text.size() >= s.longest.text.size()) s.longest = old;

  auto keep_text = [&](const NoteText& n, const char* reason) {
    int64_t id = keep(n, reason, now);
    if (info.kept) *info.kept = id;
    s.longest = {};
    if (++kept_since_prune_ >= 50) prune(now);
    else thin(n.uid, now);
  };

  if (is_blank(old) && std::string(info.why) != "restore") return;
  const bool removed = is_large(lost_bytes(old.text, text), old.text.size()) || objects(content) < objects(old.content);
  if (info.keep || new_source) return keep_text(old, info.why);
  if (info.base && info.base != old.updated_at) return keep_text(old, "other");  // written elsewhere in the meantime
  if (removed) return keep_text(old, "removed");
  // deleted bit by bit: keep the text from before it began to shrink
  if (s.longest.text.size() > text.size() && is_large(s.longest.text.size() - text.size(), s.longest.text.size()))
    return keep_text(NoteText(s.longest), "removed");

  int64_t last = old.created_at;
  {
    Stmt q(db_, "SELECT MAX(taken_at) FROM note_versions WHERE note_uid = ?");
    q.bind(1, old.uid);
    if (q.step()) last = std::max(last, q.col_int(0));
  }
  if (now - last >= kMergeMs) keep_text(old, "edit");
}

int64_t History::keep(const NoteText& n, const std::string& reason, int64_t now) {
  const std::string hash = text_hash(n.title, n.content);
  {
    Stmt s(db_, "SELECT id FROM note_versions WHERE note_uid = ? AND hash = ?");
    s.bind(1, n.uid).bind(2, hash);
    if (s.step()) {
      const int64_t id = s.col_int(0);
      Stmt(db_, "UPDATE note_versions SET taken_at = ?, at = MAX(at, ?) WHERE id = ?").bind(1, now).bind(2, n.updated_at).bind(3, id).run();
      return id;
    }
  }
  std::vector<int64_t> ids;
  Stmt add(db_, "INSERT INTO history_chunks(hash, refs, data) VALUES (?, 1, ?) "
                "ON CONFLICT(hash) DO UPDATE SET refs = refs + 1 RETURNING id");
  for (size_t at = 0; at < n.content.size();) {
    const size_t len = chunk_length(n.content.data() + at, n.content.size() - at);
    const std::string data = n.content.substr(at, len);
    add.bind(1, Sha256::of(data)).bind_blob(2, data.data(), data.size());
    if (add.step()) ids.push_back(add.col_int(0));
    add.run();
    add.reset();
    at += len;
  }
  const std::string chunks = pack(ids);
  Stmt(db_, "INSERT INTO note_versions(note_uid, at, taken_at, reason, title, size, hash, chunks) VALUES (?, ?, ?, ?, ?, ?, ?, ?)")
      .bind(1, n.uid).bind(2, n.updated_at).bind(3, now).bind(4, reason).bind(5, n.title)
      .bind(6, static_cast<int64_t>(n.content.size())).bind(7, hash).bind_blob(8, chunks.data(), chunks.size()).run();
  return db_.last_insert_id();
}

std::vector<Version> History::list(const std::string& uid) {
  Stmt s(db_, "SELECT id, at, reason, title, size FROM note_versions WHERE note_uid = ? ORDER BY at DESC, id DESC");
  s.bind(1, uid);
  std::vector<Version> out;
  while (s.step()) out.push_back({s.col_int(0), s.col_int(1), s.col_text(2), s.col_text(3), s.col_int(4)});
  return out;
}

std::optional<Version> History::get(const std::string& uid, int64_t version, std::string& content) {
  Stmt s(db_, "SELECT id, at, reason, title, size, chunks FROM note_versions WHERE id = ? AND note_uid = ?");
  s.bind(1, version).bind(2, uid);
  if (!s.step()) return std::nullopt;
  Version v{s.col_int(0), s.col_int(1), s.col_text(2), s.col_text(3), s.col_int(4)};
  content.clear();
  Stmt c(db_, "SELECT data FROM history_chunks WHERE id = ?");
  for (int64_t id : unpack(s.col_blob(5))) {
    c.bind(1, id);
    if (c.step()) content += c.col_blob(0);
    c.reset();
  }
  if (static_cast<int64_t>(content.size()) != v.size) throw DbError("this version is damaged");
  return v;
}

int64_t History::version_at(const std::string& uid, int64_t at) {
  Stmt s(db_, "SELECT id FROM note_versions WHERE note_uid = ? AND at = ?");
  s.bind(1, uid).bind(2, at);
  return s.step() ? s.col_int(0) : 0;
}

void History::remove_version(int64_t id) {
  std::string chunks;
  {
    Stmt s(db_, "DELETE FROM note_versions WHERE id = ? RETURNING chunks");
    s.bind(1, id);
    if (!s.step()) return;
    chunks = s.col_blob(0);
    s.run();
  }
  Stmt less(db_, "UPDATE history_chunks SET refs = refs - 1 WHERE id = ?");
  Stmt gone(db_, "DELETE FROM history_chunks WHERE id = ? AND refs <= 0");
  for (int64_t c : unpack(chunks)) {
    less.bind(1, c).run();
    less.reset();
    gone.bind(1, c).run();
    gone.reset();
  }
}

// All versions of the last day (a week for those kept for a special reason), then the last one of each
// day for a month, then the last one of each week.
void History::thin(const std::string& uid, int64_t now) {
  std::vector<int64_t> drop;
  {
    Stmt s(db_, "SELECT id, at, reason FROM note_versions WHERE note_uid = ? "
                "AND id NOT IN (SELECT version FROM deleted_notes WHERE uid = ?) ORDER BY at DESC, id DESC");
    s.bind(1, uid).bind(2, uid);
    std::set<std::pair<char, int64_t>> seen;
    int kept = 0;
    while (s.step()) {
      const int64_t at = s.col_int(1), age = now - at;
      bool keep = age < kDay || (age < 7 * kDay && s.col_text(2) != "edit");
      if (!keep) keep = seen.insert(age < 30 * kDay ? std::pair{'d', local_day(at)} : std::pair{'w', at / (7 * kDay)}).second;
      if (keep && ++kept <= kMaxPerNote) continue;
      drop.push_back(s.col_int(0));
    }
  }
  for (int64_t id : drop) remove_version(id);
}

int64_t History::bytes() {
  Stmt s(db_, "SELECT (SELECT COALESCE(SUM(length(data)), 0) FROM history_chunks) + (SELECT COALESCE(SUM(length(chunks)), 0) FROM note_versions)");
  s.step();
  return s.col_int(0);
}

void History::prune(int64_t now, int64_t max_bytes) {
  kept_since_prune_ = 0;
  std::vector<std::string> uids;
  {
    Stmt s(db_, "SELECT DISTINCT note_uid FROM note_versions");
    while (s.step()) uids.push_back(s.col_text(0));
  }
  for (const auto& uid : uids) thin(uid, now);

  // Too much altogether: the oldest go first, but every note keeps its latest version and the trash stays.
  while (bytes() > max_bytes) {
    std::vector<int64_t> oldest;
    {
      Stmt s(db_, "SELECT id FROM note_versions v WHERE id NOT IN (SELECT version FROM deleted_notes) "
                  "AND EXISTS (SELECT 1 FROM note_versions w WHERE w.note_uid = v.note_uid AND w.at > v.at) ORDER BY at LIMIT 20");
      while (s.step()) oldest.push_back(s.col_int(0));
    }
    if (oldest.empty()) break;
    for (int64_t id : oldest) remove_version(id);
  }
}

// ---- trash ----------------------------------------------------------------------

void History::deleted(int64_t note_id, const NoteText& n, const std::string& path, const std::string& trash,
                      const std::string& batch, int64_t now) {
  sessions_.erase(n.uid);
  // an empty note nobody wrote anything in is not worth keeping
  if (is_blank(n) && n.title.empty() && list(n.uid).empty()) return;
  json extra = {{"exams", json::array()}, {"explain", json::array()}};
  {
    Stmt s(db_, "SELECT e.uid FROM exams e JOIN exam_notes en ON en.exam_id = e.id WHERE en.note_id = ?");
    s.bind(1, note_id);
    while (s.step()) extra["exams"].push_back(s.col_text(0));
    Stmt x(db_, "SELECT ts, score FROM explain_attempts WHERE note_id = ? ORDER BY ts");
    x.bind(1, note_id);
    while (x.step()) extra["explain"].push_back({x.col_int(0), x.col_double(1)});
  }
  const int64_t version = keep(n, "deleted", now);
  Stmt(db_, "INSERT OR REPLACE INTO deleted_notes(uid, note_id, title, path, trash, batch, at, version, extra) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)")
      .bind(1, n.uid).bind(2, note_id).bind(3, n.title).bind(4, path).bind(5, trash).bind(6, batch).bind(7, now)
      .bind(8, version).bind(9, extra.dump()).run();
}

namespace {
constexpr const char* kTrashColumns = "SELECT uid, note_id, title, path, trash, batch, at, version FROM deleted_notes ";
DeletedNote deleted_row(const Stmt& s) {
  return {s.col_text(0), s.col_int(1), s.col_text(2), s.col_text(3), s.col_text(4), s.col_text(5), s.col_int(6), s.col_int(7)};
}
}  // namespace

std::vector<DeletedNote> History::trash() {
  Stmt s(db_, (std::string(kTrashColumns) + "ORDER BY at DESC, path").c_str());
  std::vector<DeletedNote> out;
  while (s.step()) out.push_back(deleted_row(s));
  return out;
}

std::optional<DeletedNote> History::trashed(const std::string& uid) {
  Stmt s(db_, (std::string(kTrashColumns) + "WHERE uid = ?").c_str());
  s.bind(1, uid);
  if (!s.step()) return std::nullopt;
  return deleted_row(s);
}

std::string History::uid_of_returning(int64_t note_id, const std::string& title) {
  // local ids are used again, so the title has to match as well
  Stmt s(db_, "SELECT uid FROM deleted_notes WHERE note_id = ? AND title = ? ORDER BY at DESC LIMIT 1");
  s.bind(1, note_id).bind(2, title);
  return s.step() ? s.col_text(0) : "";
}

void History::undeleted(int64_t note_id, const std::string& uid) {
  std::string text;
  {
    Stmt s(db_, "DELETE FROM deleted_notes WHERE uid = ? RETURNING extra");
    s.bind(1, uid);
    if (!s.step()) return;
    text = s.col_text(0);
    s.run();
  }
  const json extra = json::parse(text, nullptr, false);
  if (!extra.is_object()) return;
  for (const auto& e : extra.value("exams", json::array()))
    if (e.is_string())
      Stmt(db_, "INSERT OR IGNORE INTO exam_notes(exam_id, note_id) SELECT id, ? FROM exams WHERE uid = ?")
          .bind(1, note_id).bind(2, e.get<std::string>()).run();
  for (const auto& e : extra.value("explain", json::array()))
    if (e.is_array() && e.size() == 2 && e[0].is_number() && e[1].is_number())
      Stmt(db_, "INSERT OR IGNORE INTO explain_attempts(note_id, ts, score) VALUES (?, ?, ?)")
          .bind(1, note_id).bind(2, e[0].get<int64_t>()).bind(3, e[1].get<double>()).run();
}

void History::purge(const std::string& uid) {
  for (const auto& v : list(uid)) remove_version(v.id);
  Stmt(db_, "DELETE FROM card_memory WHERE note_uid = ?").bind(1, uid).run();
  Stmt(db_, "DELETE FROM deleted_notes WHERE uid = ?").bind(1, uid).run();
}

// ---- cards --------------------------------------------------------------------------

void History::remember_card(int64_t card_id, const std::string& note_uid) {
  Stmt c(db_, "SELECT key, state, stability, difficulty, due, last_review, reps, lapses, created_at FROM cards WHERE id = ? AND reps > 0");
  c.bind(1, card_id);
  if (!c.step()) return;
  json data = {{"state", c.col_int(1)}, {"stability", c.col_double(2)}, {"difficulty", c.col_double(3)}, {"due", c.col_int(4)},
               {"last_review", c.col_int(5)}, {"reps", c.col_int(6)}, {"lapses", c.col_int(7)}, {"created_at", c.col_int(8)},
               {"log", json::array()}};
  Stmt r(db_, "SELECT ts, rating, state_before FROM review_log WHERE card_id = ? ORDER BY id");
  r.bind(1, card_id);
  while (r.step()) data["log"].push_back({r.col_int(0), r.col_int(1), r.col_int(2)});
  Stmt(db_, "INSERT OR REPLACE INTO card_memory(note_uid, key, data) VALUES (?, ?, ?)")
      .bind(1, note_uid).bind(2, c.col_text(0)).bind(3, data.dump()).run();
}

bool History::remembers(const std::string& note_uid) {
  Stmt s(db_, "SELECT 1 FROM card_memory WHERE note_uid = ? LIMIT 1");
  s.bind(1, note_uid);
  return s.step();
}

void History::recall_card(int64_t card_id, const std::string& note_uid, const std::string& key) {
  std::string text;
  {
    Stmt s(db_, "DELETE FROM card_memory WHERE note_uid = ? AND key = ? RETURNING data");
    s.bind(1, note_uid).bind(2, key);
    if (!s.step()) return;
    text = s.col_text(0);
    s.run();
  }
  const json d = json::parse(text, nullptr, false);
  if (!d.is_object()) return;
  auto i = [&](const char* k) { return d.value(k, int64_t{0}); };
  Stmt(db_, "UPDATE cards SET state = ?, stability = ?, difficulty = ?, due = ?, last_review = ?, reps = ?, lapses = ?, created_at = ? WHERE id = ?")
      .bind(1, i("state")).bind(2, d.value("stability", 0.0)).bind(3, d.value("difficulty", 0.0)).bind(4, i("due"))
      .bind(5, i("last_review")).bind(6, i("reps")).bind(7, i("lapses")).bind(8, i("created_at")).bind(9, card_id).run();
  Stmt log(db_, "INSERT OR IGNORE INTO review_log(card_id, ts, rating, state_before) VALUES (?, ?, ?, ?)");
  for (const auto& r : d.value("log", json::array())) {
    if (!r.is_array() || r.size() != 3) continue;
    log.bind(1, card_id).bind(2, r[0].get<int64_t>()).bind(3, r[1].get<int64_t>()).bind(4, r[2].get<int64_t>()).run();
    log.reset();
  }
}

// ---- change log -----------------------------------------------------------------------

void History::log_folder(const std::string& op, const std::string& from, const std::string& to) {
  // every step counts and the order matters, so these entries are never replaced: each has its own uid
  Stmt(db_, ("INSERT INTO changes(kind, uid, op, at, data) VALUES ('folder', lower(hex(randomblob(16))), ?, " + kNow + ", ?)").c_str())
      .bind(1, op).bind(2, json{{"from", from}, {"to", to}}.dump()).run();
}

std::vector<Change> History::changes(int64_t since, int limit) {
  Stmt s(db_, "SELECT seq, kind, uid, op, at, data FROM changes WHERE seq > ? ORDER BY seq LIMIT ?");
  s.bind(1, since).bind(2, static_cast<int64_t>(limit));
  std::vector<Change> out;
  while (s.step()) {
    json data = json::parse(s.col_text(5), nullptr, false);
    out.push_back({s.col_int(0), s.col_text(1), s.col_text(2), s.col_text(3), s.col_int(4), data.is_discarded() ? json() : data});
  }
  return out;
}
