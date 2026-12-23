#include "sync_store.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "content.hpp"
#include "secrets.hpp"
#include "sha256.hpp"
#include "sync_canvas.hpp"
#include "vault.hpp"

using json = nlohmann::json;

namespace {

constexpr const char* kSchema = R"sql(
  -- How far this vault is with each partner, see docs/SYNC_DESIGN.md. The partners themselves (keys, names)
  -- are in the settings folder: a copied vault must not take them along.
  CREATE TABLE IF NOT EXISTS sync_state (name TEXT PRIMARY KEY, value TEXT NOT NULL);
  CREATE TABLE IF NOT EXISTS sync_peers (
    peer      TEXT PRIMARY KEY,
    vault     TEXT NOT NULL,
    epoch     TEXT NOT NULL,
    got_notes INTEGER NOT NULL,
    got_rest  INTEGER NOT NULL,
    sent      INTEGER NOT NULL,
    linked_at INTEGER NOT NULL,
    last_at   INTEGER NOT NULL
  );
  -- The last common state of each thing, with its text: earlier versions are thinned out, this is not.
  CREATE TABLE IF NOT EXISTS sync_base (
    peer   TEXT NOT NULL,
    key    TEXT NOT NULL,
    mine   TEXT NOT NULL,
    theirs TEXT NOT NULL,
    value  TEXT NOT NULL,
    at     INTEGER NOT NULL,
    PRIMARY KEY (peer, key)
  ) WITHOUT ROWID;
  CREATE INDEX IF NOT EXISTS sync_base_key ON sync_base(key);
  -- With more than one partner: the last common texts before that one. Two partners that got a text by way of a
  -- third then find out that they have it in common.
  CREATE TABLE IF NOT EXISTS sync_texts (
    key     TEXT NOT NULL,
    hash    TEXT NOT NULL,
    at      INTEGER NOT NULL,
    title   TEXT NOT NULL,
    content TEXT NOT NULL,
    PRIMARY KEY (key, hash)
  ) WITHOUT ROWID;
  CREATE TABLE IF NOT EXISTS sync_seen (key TEXT NOT NULL, hash TEXT NOT NULL, stamp INTEGER NOT NULL, PRIMARY KEY (key, hash)) WITHOUT ROWID;
  CREATE TABLE IF NOT EXISTS sync_canvas (path TEXT PRIMARY KEY, hash TEXT NOT NULL) WITHOUT ROWID;  -- as last seen
  CREATE TABLE IF NOT EXISTS sync_todo (peer TEXT NOT NULL, key TEXT NOT NULL, PRIMARY KEY (peer, key)) WITHOUT ROWID;
  CREATE TABLE IF NOT EXISTS sync_problems (peer TEXT NOT NULL, key TEXT NOT NULL, why TEXT NOT NULL, PRIMARY KEY (peer, key)) WITHOUT ROWID;
  -- Notes of an exam that have not arrived yet.
  CREATE TABLE IF NOT EXISTS sync_wait (exam_uid TEXT NOT NULL, note_uid TEXT NOT NULL, PRIMARY KEY (exam_uid, note_uid)) WITHOUT ROWID;
  -- Second versions that sync put beside a note, until somebody has looked at them.
  CREATE TABLE IF NOT EXISTS sync_copies (note_uid TEXT PRIMARY KEY) WITHOUT ROWID;

  -- The same review may arrive twice.
  DELETE FROM review_log WHERE id NOT IN (SELECT MIN(id) FROM review_log GROUP BY card_id, ts);
  CREATE UNIQUE INDEX IF NOT EXISTS review_log_once ON review_log(card_id, ts);
  DELETE FROM explain_attempts WHERE id NOT IN (SELECT MIN(id) FROM explain_attempts GROUP BY note_id, ts);
  CREATE UNIQUE INDEX IF NOT EXISTS explain_attempts_once ON explain_attempts(note_id, ts);

  -- For the change log: attempts to explain a note, and the folder of a note that is new.
  DROP TRIGGER IF EXISTS explain_log_new;
  CREATE TRIGGER explain_log_new AFTER INSERT ON explain_attempts BEGIN
    DELETE FROM changes WHERE kind = 'explain' AND uid = (SELECT uid FROM notes WHERE id = new.note_id);
    INSERT INTO changes(kind, uid, op, at) SELECT 'explain', uid, 'put', CAST((julianday('now') - 2440587.5) * 86400000 AS INTEGER) FROM notes WHERE id = new.note_id;
  END;
  DROP TRIGGER IF EXISTS note_log_placed;
  CREATE TRIGGER note_log_placed AFTER INSERT ON vault_files WHEN instr(new.path, '/') > 0 BEGIN
    DELETE FROM changes WHERE kind = 'note' AND uid = (SELECT uid FROM notes WHERE id = new.note_id);
    INSERT INTO changes(kind, uid, op, at) SELECT 'note', uid, 'put', CAST((julianday('now') - 2440587.5) * 86400000 AS INTEGER) FROM notes WHERE id = new.note_id;
  END;
  -- An exam gets a note that arrived after it.
  DROP TRIGGER IF EXISTS note_awaited;
  CREATE TRIGGER note_awaited AFTER INSERT ON notes WHEN new.uid != '' AND EXISTS (SELECT 1 FROM sync_wait WHERE note_uid = new.uid) BEGIN
    INSERT OR IGNORE INTO exam_notes(exam_id, note_id) SELECT e.id, new.id FROM sync_wait w JOIN exams e ON e.uid = w.exam_uid WHERE w.note_uid = new.uid;
    DELETE FROM sync_wait WHERE note_uid = new.uid;
  END;
)sql";

int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string random_hex(size_t bytes) {
  static const char* d = "0123456789abcdef";
  std::string out;
  for (unsigned char c : secrets::random_bytes(bytes)) out += {d[c >> 4], d[c & 15]};
  return out;
}

std::string parent_of(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? "" : path.substr(0, slash);
}

std::string dump(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// {"note", uid}, or {"card", uid, card key}
std::pair<std::string, std::string> split_card(const std::string& rest) { return {rest.substr(0, 32), rest.substr(33)}; }

json state_json(const fsrs::CardState& c) {
  return {{"state", static_cast<int>(c.state)}, {"stability", c.stability}, {"difficulty", c.difficulty}, {"due", c.due},
          {"last_review", c.last_review}, {"reps", c.reps}, {"lapses", c.lapses}};
}

fsrs::CardState state_of(const json& j) {
  fsrs::CardState c;
  if (!j.is_object()) return c;
  c.state = static_cast<fsrs::State>(j.value("state", 0));
  c.stability = j.value("stability", 0.0);
  c.difficulty = j.value("difficulty", 0.0);
  c.due = j.value("due", int64_t{0});
  c.last_review = j.value("last_review", int64_t{0});
  c.reps = j.value("reps", 0);
  c.lapses = j.value("lapses", 0);
  return c;
}

}  // namespace

bool is_uid(const std::string& s) {
  return s.size() == 32 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::pair<std::string, std::string> split_key(const std::string& key) {
  const size_t colon = key.find(':');
  if (colon == std::string::npos || key.size() > 20'000) throw std::invalid_argument("invalid key");
  const std::string kind = key.substr(0, colon), rest = key.substr(colon + 1);
  bool ok = false;
  if (kind == "note" || kind == "exam" || kind == "explain") ok = is_uid(rest);
  else if (kind == "card") ok = rest.size() > 33 && rest[32] == '/' && is_uid(rest.substr(0, 32));
  else if (kind == "meta") ok = !rest.empty() && rest.size() <= 2000 && Vault::clean_folder(rest) == rest;
  else if (kind == "canvas") ok = sync_canvas::is_path(rest);
  if (!ok) throw std::invalid_argument("invalid key");
  return {kind, rest};
}

SyncStore::SyncStore(NoteStore& store, const std::string& device) : s_(store), db_(store.db_) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  bool first;
  {
    Stmt seen(db_, "SELECT 1 FROM sqlite_master WHERE name = 'sync_state'");
    first = !seen.step();
  }
  db_.exec(kSchema);
  if (first) db_.exec("INSERT OR IGNORE INTO changes(kind, uid, op, at) SELECT DISTINCT 'explain', n.uid, 'put', a.ts FROM explain_attempts a "
                      "JOIN notes n ON n.id = a.note_id GROUP BY n.uid");
  // progress without reviews, e.g. imported
  if (first) db_.exec("INSERT OR IGNORE INTO changes(kind, uid, op, at) SELECT 'card', n.uid || '/' || c.key, 'put', c.last_review FROM cards c "
                      "JOIN notes n ON n.id = c.note_id WHERE c.reps > 0");
  if (state("device") != device) {
    for (const char* t : {"sync_peers", "sync_base", "sync_todo", "sync_problems", "sync_canvas"}) db_.exec((std::string("DELETE FROM ") + t).c_str());
    set_state("device", device);
    set_state("vault", random_hex(16));
  }
  tx.commit();
}

std::string SyncStore::state(const std::string& name) {
  Stmt s(db_, "SELECT value FROM sync_state WHERE name = ?");
  s.bind(1, name);
  return s.step() ? s.col_text(0) : "";
}

void SyncStore::set_state(const std::string& name, const std::string& value) {
  Stmt(db_, "INSERT OR REPLACE INTO sync_state(name, value) VALUES (?, ?)").bind(1, name).bind(2, value).run();
}

std::string SyncStore::vault() {
  std::lock_guard lock(s_.mu_);
  return state("vault");
}

std::string SyncStore::offline_id() {
  std::lock_guard lock(s_.mu_);
  std::string id = state("offline");
  if (id.empty()) set_state("offline", id = random_hex(16));
  return id;
}

bool SyncStore::ever_had(const std::string& note_uid) {
  std::lock_guard lock(s_.mu_);
  if (id_locked(note_uid)) return true;
  Stmt s(db_, "SELECT 1 FROM changes WHERE kind = 'note' AND uid = ?");  // deletions stay in there
  return s.bind(1, note_uid).step();
}

int64_t SyncStore::last_seq() {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT seq FROM sqlite_sequence WHERE name = 'changes'");
  return s.step() ? s.col_int(0) : 0;
}

int SyncStore::count_notes() {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT COUNT(*) FROM notes");
  s.step();
  return static_cast<int>(s.col_int(0));
}

void SyncStore::backup(const std::string& file) {
  std::lock_guard lock(s_.mu_);
  Stmt(db_, "VACUUM INTO ?").bind(1, file).run();
}

// ---- change log ---------------------------------------------------------------------

std::vector<SyncChange> SyncStore::changes(Kind kind, int64_t after, int64_t until, int limit) {
  const char* which = kind == Kind::Notes ? "kind IN ('note', 'canvas')" : kind == Kind::Folders ? "kind = 'folder'" : "kind IN ('card', 'exam', 'folder_meta', 'explain')";
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, (std::string("SELECT seq, kind, uid, op, at, data FROM changes WHERE seq > ? AND seq <= ? AND ") + which + " ORDER BY seq LIMIT ?").c_str());
  s.bind(1, after).bind(2, until).bind(3, static_cast<int64_t>(limit));
  std::vector<SyncChange> out;
  while (s.step()) {
    std::string k = s.col_text(1);
    if (k == "folder_meta") k = "meta";
    out.push_back({s.col_int(0), k + ":" + (k == "folder" ? s.col_text(5) : s.col_text(2)), s.col_text(3) == "delete", s.col_int(4)});
  }
  return out;
}

void SyncStore::see_canvases(const std::string& root, const std::map<std::string, std::string>& now, const std::function<bool(const std::string&)>& missing) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  if (state("canvas_root") != root) {  // another folder: what is not in it was not deleted
    db_.exec("DELETE FROM sync_canvas");
    set_state("canvas_root", root);
  }
  std::map<std::string, std::string> before;
  {
    Stmt s(db_, "SELECT path, hash FROM sync_canvas");
    while (s.step()) before[s.col_text(0)] = s.col_text(1);
  }
  for (const auto& [path, hash] : now) {
    if (const auto it = before.find(path); (it != before.end() && it->second == hash) || !sync_canvas::is_path(path)) continue;
    Stmt(db_, "INSERT OR REPLACE INTO sync_canvas(path, hash) VALUES (?, ?)").bind(1, path).bind(2, hash).run();
    log("canvas", path, "put");
  }
  for (const auto& [path, _] : before) {
    if (now.count(path) || !missing(path)) continue;
    Stmt(db_, "DELETE FROM sync_canvas WHERE path = ?").bind(1, path).run();
    log("canvas", path, "delete");
  }
  tx.commit();
}

void SyncStore::wrote_canvas(const std::string& path, const std::string& hash) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  if (hash.empty()) Stmt(db_, "DELETE FROM sync_canvas WHERE path = ?").bind(1, path).run();
  else Stmt(db_, "INSERT OR REPLACE INTO sync_canvas(path, hash) VALUES (?, ?)").bind(1, path).bind(2, hash).run();
  log("canvas", path, hash.empty() ? "delete" : "put");
  tx.commit();
}

int SyncStore::count_canvases() {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT COUNT(*) FROM sync_canvas");
  return s.step() ? static_cast<int>(s.col_int(0)) : 0;
}

void SyncStore::log(const std::string& kind, const std::string& uid, const std::string& op) {
  Stmt(db_, "DELETE FROM changes WHERE kind = ? AND uid = ?").bind(1, kind).bind(2, uid).run();
  Stmt(db_, "INSERT INTO changes(kind, uid, op, at) VALUES (?, ?, ?, ?)").bind(1, kind).bind(2, uid).bind(3, op).bind(4, now_ms()).run();
}

// ---- values ------------------------------------------------------------------------------

std::string SyncStore::hash(const std::string& key, const json& v) {
  if (!v.is_object()) return "";
  json counts = v;
  if (key.rfind("note:", 0) == 0) counts.erase("created"), counts.erase("updated");
  // the schedule follows from the reviews; it only counts where there are none
  if (key.rfind("card:", 0) == 0 && v.contains("reviews") && !v["reviews"].empty()) counts.erase("state");
  return Sha256::of(dump(counts));
}

// The index on notes.uid leaves out empty ones, so SQLite only uses it if a query does the same.
int64_t SyncStore::id_locked(const std::string& uid) {
  Stmt s(db_, "SELECT id FROM notes WHERE uid = ? AND uid != ''");
  s.bind(1, uid);
  return s.step() ? s.col_int(0) : 0;
}

int64_t SyncStore::note_id(const std::string& uid) {
  std::lock_guard lock(s_.mu_);
  return id_locked(uid);
}

namespace {
void each_link(json& node, const std::function<void(json&)>& f) {
  if (!node.is_object()) return;
  if (node.contains("type") && node["type"] == "pageLink" && node.contains("attrs") && node["attrs"].is_object()) f(node["attrs"]);
  if (node.contains("content") && node["content"].is_array())
    for (auto& c : node["content"]) each_link(c, f);
}
}  // namespace

// Links to subpages hold the local number of the note. On the way they hold its uid.
std::string SyncStore::to_wire(const std::string& content) {
  if (!content.empty() && content[0] == '{' && content.find("\"pageLink\"") == std::string::npos) return content;
  json doc = parse_content(content);
  each_link(doc, [&](json& a) {
    if (a.contains("noteId") && a["noteId"].is_number_integer()) {
      Stmt s(db_, "SELECT uid FROM notes WHERE id = ?");
      s.bind(1, a["noteId"].get<int64_t>());
      if (s.step()) a["noteUid"] = s.col_text(0);
    }
    a.erase("noteId");
  });
  return dump(doc);
}

std::string SyncStore::from_wire(const std::string& content) {
  if (content.find("\"pageLink\"") == std::string::npos) return content;
  json doc = parse_content(content);
  each_link(doc, [&](json& a) {
    const std::string uid = str_attr(a, "noteUid");
    const int64_t id = is_uid(uid) ? id_locked(uid) : 0;
    a["noteId"] = id ? json(id) : json(nullptr);
    if (id || !is_uid(uid)) a.erase("noteUid");  // otherwise the note may still arrive, see resolve_links
  });
  return dump(doc);
}

std::vector<int64_t> SyncStore::resolve_links() {
  std::lock_guard lock(s_.mu_);
  std::vector<std::pair<int64_t, std::string>> open;
  {
    Stmt s(db_, "SELECT id, content FROM notes WHERE content LIKE '%\"noteUid\"%'");
    while (s.step()) open.emplace_back(s.col_int(0), s.col_text(1));
  }
  std::vector<int64_t> changed;
  for (const auto& [id, content] : open) {
    const std::string now = from_wire(content);
    if (now == content) continue;
    // the same text for everybody else: not worth a version
    Stmt(db_, "UPDATE notes SET content = ?, updated_at = updated_at + 1 WHERE id = ?").bind(1, now).bind(2, id).run();
    changed.push_back(id);
  }
  return changed;
}

SyncThing SyncStore::read(const std::string& key) {
  std::lock_guard lock(s_.mu_);
  SyncThing t = read_locked(key);
  if (key.rfind("card:", 0) != 0 && key.rfind("explain:", 0) != 0) t.stamp = stamp_locked(key, t.hash, t.at);  // those are only added to
  return t;
}

int64_t SyncStore::stamp_locked(const std::string& key, const std::string& hash, int64_t at) {
  int64_t last = 0;
  {
    Stmt s(db_, "SELECT hash, stamp FROM sync_seen WHERE key = ? ORDER BY stamp DESC LIMIT 1");
    s.bind(1, key);
    if (s.step()) {
      last = s.col_int(1);
      if (s.col_text(0) == hash) return last;
    } else if (hash.empty() && !at) {
      return 0;  // there never was such a thing
    }
  }
  const int64_t now = std::max(last + 1, at);
  see_locked(key, hash, now);
  return now;
}

void SyncStore::see_locked(const std::string& key, const std::string& hash, int64_t stamp) {
  Stmt(db_, "INSERT OR REPLACE INTO sync_seen(key, hash, stamp) VALUES (?, ?, ?)").bind(1, key).bind(2, hash).bind(3, stamp).run();
  Stmt(db_, "DELETE FROM sync_seen WHERE key = ?1 AND hash NOT IN (SELECT hash FROM sync_seen WHERE key = ?1 ORDER BY stamp DESC LIMIT 100)").bind(1, key).run();
}

void SyncStore::adopt(const std::string& key, const std::string& hash, int64_t stamp) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT COALESCE(MAX(stamp), 0) FROM sync_seen WHERE key = ? AND hash <> ?");
  s.bind(1, key).bind(2, hash).step();
  see_locked(key, hash, std::max(stamp, s.col_int(0) + 1));
}

bool SyncStore::left_behind(const std::string& key, const SyncThing& ours, const std::string& hash, int64_t stamp) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT 1 FROM sync_seen WHERE key = ? AND hash = ?");
  return s.bind(1, key).bind(2, hash).step() && std::pair(stamp, hash) < std::pair(ours.stamp, ours.hash);
}

SyncThing SyncStore::read_locked(const std::string& key) {
  const auto [kind, rest] = split_key(key);
  SyncThing t;
  {
    Stmt s(db_, "SELECT at FROM changes WHERE kind = ? AND uid = ?");
    s.bind(1, kind == "meta" ? "folder_meta" : kind).bind(2, rest);
    if (s.step()) t.at = s.col_int(0);
  }
  if (kind == "note") {
    Stmt s(db_, "SELECT n.title, n.content, n.created_at, n.updated_at, COALESCE(v.path, '') FROM notes n LEFT JOIN vault_files v ON v.note_id = n.id WHERE n.uid = ? AND n.uid != ''");
    s.bind(1, rest);
    if (s.step()) {
      t.version = s.col_int(3);
      t.value = {{"title", s.col_text(0)}, {"folder", parent_of(s.col_text(4))}, {"content", to_wire(s.col_text(1))},
                 {"created", s.col_int(2)}, {"updated", t.version}};
    }
  } else if (kind == "card") {
    const auto [uid, card] = split_card(rest);
    Stmt s(db_, "SELECT c.id, c.state, c.stability, c.difficulty, c.due, c.last_review, c.reps, c.lapses FROM cards c JOIN notes n ON n.id = c.note_id "
                "WHERE n.uid = ? AND n.uid != '' AND c.key = ?");
    s.bind(1, uid).bind(2, card);
    if (s.step()) {
      const fsrs::CardState c{static_cast<fsrs::State>(s.col_int(1)), s.col_double(2), s.col_double(3), s.col_int(4), s.col_int(5),
                              static_cast<int>(s.col_int(6)), static_cast<int>(s.col_int(7))};
      json reviews = json::array();
      Stmt r(db_, "SELECT ts, rating FROM review_log WHERE card_id = ? ORDER BY ts");
      r.bind(1, s.col_int(0));
      while (r.step()) reviews.push_back({r.col_int(0), r.col_int(1)});
      if (c.reps > 0 || !reviews.empty()) t.value = {{"reviews", reviews}, {"state", state_json(c)}};
    } else {
      // the question is not in the note at the moment, or the note is in the trash
      Stmt m(db_, "SELECT data FROM card_memory WHERE note_uid = ? AND key = ?");
      m.bind(1, uid).bind(2, card);
      if (m.step()) {
        const json d = json::parse(m.col_text(0), nullptr, false);
        std::map<int64_t, int64_t> log;
        if (d.is_object() && d.contains("log") && d["log"].is_array())
          for (const auto& r : d["log"])
            if (r.is_array() && r.size() >= 2 && r[0].is_number_integer() && r[1].is_number_integer()) log.emplace(r[0].get<int64_t>(), r[1].get<int64_t>());
        json reviews = json::array();
        for (const auto& [ts, rating] : log) reviews.push_back({ts, rating});
        if (d.is_object()) t.value = {{"reviews", reviews}, {"state", state_json(state_of(d))}};
      }
    }
  } else if (kind == "explain") {
    json attempts = json::array();
    Stmt s(db_, "SELECT a.ts, a.score FROM explain_attempts a JOIN notes n ON n.id = a.note_id WHERE n.uid = ? AND n.uid != '' ORDER BY a.ts");
    s.bind(1, rest);
    while (s.step()) attempts.push_back({s.col_int(0), s.col_double(1)});
    if (!attempts.empty()) t.value = {{"attempts", attempts}};
  } else if (kind == "exam") {
    Stmt s(db_, "SELECT id, name, date FROM exams WHERE uid = ? AND uid != ''");
    s.bind(1, rest);
    if (s.step()) {
      std::set<std::string> notes;
      Stmt n(db_, "SELECT n.uid FROM exam_notes en JOIN notes n ON n.id = en.note_id WHERE en.exam_id = ? UNION SELECT note_uid FROM sync_wait WHERE exam_uid = ?");
      n.bind(1, s.col_int(0)).bind(2, rest);
      while (n.step()) notes.insert(n.col_text(0));
      t.value = {{"name", s.col_text(1)}, {"date", s.col_int(2)}, {"notes", notes}};
    }
  } else if (kind == "meta") {
    Stmt s(db_, "SELECT color, icon FROM folder_meta WHERE path = ?");
    s.bind(1, rest);
    if (s.step()) t.value = {{"color", s.col_text(0)}, {"icon", s.col_text(1)}};
  } else if (kind == "canvas" && canvas_text) {
    // A file that cannot be read has a value nobody accepts, so it is neither overwritten nor taken for deleted.
    try {
      if (const auto text = canvas_text(rest)) t.value = {{"text", *text}};
    } catch (const std::exception&) {
      t.value = {{"unreadable", true}};
    }
  }
  t.hash = hash(key, t.value);
  return t;
}

// ---- notes ----------------------------------------------------------------------------------

std::optional<std::pair<int64_t, int64_t>> SyncStore::write_note(const std::string& uid, const json& v, int64_t expect, const std::string& peer, const SyncBase* base) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  const int64_t now = now_ms();
  const std::string title = v["title"], content = from_wire(v["content"]);
  int64_t id = id_locked(uid), version = expect;
  if (id) {
    auto old = s_.text_locked(id);
    if (!old || old->updated_at != expect) return std::nullopt;
    const int64_t at = std::max(old->updated_at + 1, std::min(now, v["updated"].get<int64_t>()));
    if (old->title != title || old->content != content) {
      Stmt(db_, "UPDATE notes SET title = ?, content = ?, updated_at = ? WHERE id = ?").bind(1, title).bind(2, content).bind(3, at).bind(4, id).run();
      version = at;
      s_.history_.saved(*old, title, content, s_.index_note(id, content, uid), {"sync", true}, now);
      s_.wrote_locked(*old, version, "");
    }
  } else {
    if (expect) return std::nullopt;
    const int64_t updated = std::min(now, v["updated"].get<int64_t>());
    Stmt(db_, "INSERT INTO notes(title, content, created_at, updated_at, uid, id) VALUES (?, ?, ?, ?, ?, ?)")
        .bind(1, title).bind(2, content).bind(3, std::min(updated, v["created"].get<int64_t>())).bind(4, updated).bind(5, uid).bind(6, s_.next_id_locked()).run();
    id = db_.last_insert_id();
    version = updated;
    s_.index_note(id, content, uid);
    s_.history_.undeleted(id, uid);
  }
  if (base) set_base_locked(peer, "note:" + uid, *base);
  tx.commit();
  return std::pair{id, version};
}

std::string SyncStore::trash_file(const std::string& uid) {
  std::lock_guard lock(s_.mu_);
  auto d = s_.history_.trashed(uid);
  return d ? d->trash : "";
}

std::string SyncStore::text_hash(const std::string& title, const std::string& content) {
  return Sha256::of(title + std::string(1, '\0') + content);
}

std::vector<SyncText> SyncStore::earlier(const std::string& uid, int64_t since) {
  std::lock_guard lock(s_.mu_);
  std::vector<SyncText> out;
  {
    Stmt s(db_, "SELECT id, taken_at FROM note_versions WHERE note_uid = ? AND taken_at >= ?");
    s.bind(1, uid).bind(2, since);
    while (s.step()) {
      std::string content;
      const auto v = s_.history_.get(uid, s.col_int(0), content);
      if (!v) continue;
      content = to_wire(content);
      out.push_back({s.col_int(1), text_hash(v->title, content), v->title, content});
    }
  }
  Stmt s(db_, "SELECT at, value FROM sync_base WHERE key = ? AND at >= ?");
  s.bind(1, "note:" + uid).bind(2, since);
  while (s.step()) {
    const json v = json::parse(s.col_text(1), nullptr, false);
    if (!v.is_object() || !v.contains("title") || !v.contains("content")) continue;
    const std::string title = v["title"], content = v["content"];
    out.push_back({s.col_int(0), text_hash(title, content), title, content});
  }
  Stmt t(db_, "SELECT at, hash, title, content FROM sync_texts WHERE key = ? AND at >= ?");
  t.bind(1, "note:" + uid).bind(2, since);
  while (t.step()) out.push_back({t.col_int(0), t.col_text(1), t.col_text(2), t.col_text(3)});
  std::stable_sort(out.begin(), out.end(), [](const SyncText& a, const SyncText& b) { return a.until > b.until; });
  return out;
}

std::string SyncStore::twin(const std::string& title, const std::string& folder) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT n.uid, v.path FROM notes n JOIN vault_files v ON v.note_id = n.id WHERE n.title = ? COLLATE NOCASE");
  s.bind(1, title);
  while (s.step())
    if (parent_of(s.col_text(1)) == folder) return s.col_text(0);
  return "";
}

void SyncStore::change_uid(const std::string& from, const std::string& to) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  if (!id_locked(from) || id_locked(to)) return;
  Stmt(db_, "UPDATE notes SET uid = ? WHERE uid = ?").bind(1, to).bind(2, from).run();
  Stmt(db_, "UPDATE note_versions SET note_uid = ? WHERE note_uid = ?").bind(1, to).bind(2, from).run();
  Stmt(db_, "UPDATE OR IGNORE card_memory SET note_uid = ? WHERE note_uid = ?").bind(1, to).bind(2, from).run();
  Stmt(db_, "INSERT INTO unlike(a, b, active, at) SELECT MIN(other, ?2), MAX(other, ?2), active, at "
            "FROM (SELECT CASE a WHEN ?1 THEN b ELSE a END AS other, active, at FROM unlike WHERE a = ?1 OR b = ?1) WHERE other != ?2 "
            "ON CONFLICT(a, b) DO UPDATE SET active = excluded.active, at = excluded.at WHERE excluded.at > at")
      .bind(1, from).bind(2, to).run();
  Stmt(db_, "DELETE FROM unlike WHERE a = ?1 OR b = ?1").bind(1, from).run();
  // other partners know it by its old name, and get the reviews under the new one
  log("note", from, "delete");
  std::vector<std::string> cards;
  {
    Stmt s(db_, "SELECT uid FROM changes WHERE kind = 'card' AND substr(uid, 1, 33) = ?");
    s.bind(1, from + "/");
    while (s.step()) cards.push_back(s.col_text(0));
  }
  for (const auto& c : cards) {
    Stmt(db_, "DELETE FROM changes WHERE kind = 'card' AND uid = ?").bind(1, c).run();
    log("card", to + c.substr(32), "put");
  }
  Stmt explained(db_, "DELETE FROM changes WHERE kind = 'explain' AND uid = ? RETURNING 1");
  explained.bind(1, from);
  const bool had = explained.step();
  explained.run();
  if (had) log("explain", to, "put");
  std::vector<std::string> exams;
  {
    Stmt s(db_, "SELECT e.uid FROM exams e JOIN exam_notes en ON en.exam_id = e.id JOIN notes n ON n.id = en.note_id WHERE n.uid = ?");
    s.bind(1, to);
    while (s.step()) exams.push_back(s.col_text(0));
  }
  for (const auto& e : exams) log("exam", e, "put");
  tx.commit();
}

// ---- reviews ---------------------------------------------------------------------------------

void SyncStore::merge_card(const std::string& key, const json& theirs, const fsrs::Params& params) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  const json ours = read_locked(key).value;
  const auto [uid, card] = split_card(split_key(key).second);
  std::map<int64_t, int> mine, all;
  if (ours.is_object())
    for (const auto& r : ours["reviews"]) mine.emplace(r[0].get<int64_t>(), r[1].get<int>());
  all = mine;
  std::map<int64_t, int> other;
  for (const auto& r : theirs["reviews"]) other.emplace(r[0].get<int64_t>(), r[1].get<int>());
  for (const auto& [ts, rating] : other) {
    auto [it, added] = all.emplace(ts, rating);
    if (!added) it->second = std::min(it->second, rating);  // cannot happen, but both sides must do the same
  }
  const fsrs::CardState l = ours.is_object() ? state_of(ours["state"]) : fsrs::CardState{}, r = state_of(theirs["state"]);
  if (all == mine && ours.is_object() && (!all.empty() || l.reps >= r.reps)) return;

  fsrs::CardState next = r;
  if (all != other) {
    // New reviews on both sides: go through all of them again. Progress that began without reviews (an import)
    // is the starting point; the side that has it had fewer reviews in its log than repetitions.
    next = {};
    const auto start = [&](const fsrs::CardState& c, const std::map<int64_t, int>& log) { return c.reps > static_cast<int>(log.size()); };
    std::map<int64_t, int> todo = all;
    if (start(l, mine) || start(r, other)) {
      const bool from_ours = start(l, mine) && (!start(r, other) || l.reps >= r.reps);
      next = from_ours ? l : r;
      for (const auto& [ts, _] : from_ours ? mine : other) todo.erase(ts);
    }
    for (const auto& [ts, rating] : todo) next = fsrs::review(next, static_cast<fsrs::Rating>(rating), std::max(ts, next.last_review), params);
  }

  write_card_locked(uid, card, next, all, true);
  tx.commit();
}

bool SyncStore::add_reviews(const std::string& note_uid, const std::string& card_key, const std::map<int64_t, int>& reviews, const fsrs::Params& params) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  int64_t exam = 0;
  bool there = false;
  {
    Stmt s(db_, "SELECT (SELECT MIN(e.date) FROM exams e JOIN exam_notes en ON en.exam_id = e.id WHERE en.note_id = c.note_id AND e.date > ?) "
                "FROM cards c JOIN notes n ON n.id = c.note_id WHERE n.uid = ? AND n.uid != '' AND c.key = ?");
    s.bind(1, now_ms()).bind(2, note_uid).bind(3, card_key);
    if ((there = s.step())) exam = s.col_int(0);
  }
  const json ours = read_locked("card:" + note_uid + "/" + card_key).value;
  if (!there && !ours.is_object()) return false;

  std::map<int64_t, int> mine, fresh;
  if (ours.is_object())
    for (const auto& r : ours["reviews"]) mine.emplace(r[0].get<int64_t>(), r[1].get<int>());
  for (const auto& r : reviews)
    if (!mine.count(r.first)) fresh.insert(r);
  if (fresh.empty()) return true;

  const fsrs::CardState now = ours.is_object() ? state_of(ours["state"]) : fsrs::CardState{};
  const bool began_without = now.reps > static_cast<int>(mine.size());  // progress without reviews, see merge_card
  std::map<int64_t, int> all = mine;
  all.insert(fresh.begin(), fresh.end());
  // Later than all others: go on from here. Otherwise all of them again, in the right order.
  const bool go_on = began_without || fresh.begin()->first >= now.last_review;
  fsrs::CardState next = go_on ? now : fsrs::CardState{};
  for (const auto& [ts, rating] : go_on ? fresh : all) next = fsrs::review(next, static_cast<fsrs::Rating>(rating), std::max(ts, next.last_review), params, exam > ts ? exam : 0);
  write_card_locked(note_uid, card_key, next, all, !began_without);
  tx.commit();
  return true;
}

std::vector<std::string> SyncStore::card_keys(const std::string& note_uid) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT c.key FROM cards c JOIN notes n ON n.id = c.note_id WHERE n.uid = ?1 AND n.uid != '' UNION SELECT key FROM card_memory WHERE note_uid = ?1");
  s.bind(1, note_uid);
  std::vector<std::string> out;
  while (s.step()) out.push_back(s.col_text(0));
  return out;
}

// `began_here`: the first of the reviews was the first one ever.
void SyncStore::write_card_locked(const std::string& uid, const std::string& card, const fsrs::CardState& next, const std::map<int64_t, int>& all, bool began_here) {
  const auto before = [&](int64_t ts) { return began_here && ts == all.begin()->first ? 0 : 2; };  // only says whether this was a new card
  int64_t id = 0, created = now_ms();
  {
    Stmt s(db_, "SELECT c.id FROM cards c JOIN notes n ON n.id = c.note_id WHERE n.uid = ? AND n.uid != '' AND c.key = ?");
    s.bind(1, uid).bind(2, card);
    if (s.step()) id = s.col_int(0);
  }
  if (id) {
    Stmt(db_, "UPDATE cards SET state = ?, stability = ?, difficulty = ?, due = ?, last_review = ?, reps = ?, lapses = ? WHERE id = ?")
        .bind(1, static_cast<int64_t>(next.state)).bind(2, next.stability).bind(3, next.difficulty).bind(4, next.due).bind(5, next.last_review)
        .bind(6, static_cast<int64_t>(next.reps)).bind(7, static_cast<int64_t>(next.lapses)).bind(8, id).run();
    Stmt add(db_, "INSERT OR IGNORE INTO review_log(card_id, ts, rating, state_before) VALUES (?, ?, ?, ?)");
    for (const auto& [ts, rating] : all) {
      add.bind(1, id).bind(2, ts).bind(3, static_cast<int64_t>(rating)).bind(4, static_cast<int64_t>(before(ts))).run();
      add.reset();
    }
  } else {
    // the card gets it back as soon as its question appears in the note
    json data = state_json(next);
    data["created_at"] = created;
    data["log"] = json::array();
    for (const auto& [ts, rating] : all) data["log"].push_back({ts, rating, before(ts)});
    Stmt(db_, "INSERT OR REPLACE INTO card_memory(note_uid, key, data) VALUES (?, ?, ?)").bind(1, uid).bind(2, card).bind(3, data.dump()).run();
    log("card", uid + "/" + card, "put");
  }
}

void SyncStore::merge_explain(const std::string& key, const json& v) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  if (const int64_t id = id_locked(split_key(key).second))
    for (const auto& a : v["attempts"])
      Stmt(db_, "INSERT OR IGNORE INTO explain_attempts(note_id, ts, score) VALUES (?, ?, ?)").bind(1, id).bind(2, a[0].get<int64_t>()).bind(3, a[1].get<double>()).run();
  tx.commit();
}

// ---- exams, folder colours ------------------------------------------------------------------------

bool SyncStore::write_exam(const std::string& key, const json& v, const std::string& expect) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  if (read_locked(key).hash != expect) return false;
  const std::string uid = split_key(key).second;
  Stmt(db_, "DELETE FROM sync_wait WHERE exam_uid = ?").bind(1, uid).run();
  if (v.is_null()) {
    Stmt(db_, "DELETE FROM exams WHERE uid = ?").bind(1, uid).run();
  } else {
    if (expect.empty())
      Stmt(db_, "INSERT INTO exams(name, date, created_at, uid) VALUES (?, ?, ?, ?)").bind(1, v["name"].get<std::string>()).bind(2, v["date"].get<int64_t>()).bind(3, now_ms()).bind(4, uid).run();
    else
      Stmt(db_, "UPDATE exams SET name = ?, date = ? WHERE uid = ?").bind(1, v["name"].get<std::string>()).bind(2, v["date"].get<int64_t>()).bind(3, uid).run();
    Stmt e(db_, "SELECT id FROM exams WHERE uid = ?");
    e.bind(1, uid);
    e.step();
    const int64_t exam = e.col_int(0);
    std::vector<int64_t> notes;
    for (const auto& n : v["notes"]) {
      const std::string note = n;
      if (const int64_t id = id_locked(note)) notes.push_back(id);
      else Stmt(db_, "INSERT OR IGNORE INTO sync_wait(exam_uid, note_uid) VALUES (?, ?)").bind(1, uid).bind(2, note).run();
    }
    s_.set_exam_notes(exam, notes);
  }
  tx.commit();
  return true;
}

bool SyncStore::write_meta(const std::string& key, const json& v, const std::string& expect) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  if (read_locked(key).hash != expect) return false;
  const std::string path = split_key(key).second;
  Stmt(db_, "DELETE FROM folder_meta WHERE path = ?").bind(1, path).run();
  if (!v.is_null()) Stmt(db_, "INSERT INTO folder_meta(path, color, icon) VALUES (?, ?, ?)").bind(1, path).bind(2, v["color"].get<std::string>()).bind(3, v["icon"].get<std::string>()).run();
  tx.commit();
  return true;
}

// ---- partners ----------------------------------------------------------------------------------------

std::optional<SyncLink> SyncStore::link(const std::string& peer) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT vault, epoch, got_notes, got_rest, sent, linked_at, last_at FROM sync_peers WHERE peer = ?");
  s.bind(1, peer);
  if (!s.step()) return std::nullopt;
  return SyncLink{s.col_text(0), s.col_text(1), s.col_int(2), s.col_int(3), s.col_int(4), s.col_int(5), s.col_int(6)};
}

void SyncStore::set_link(const std::string& peer, const SyncLink& l) {
  std::lock_guard lock(s_.mu_);
  Stmt(db_, "INSERT OR REPLACE INTO sync_peers(peer, vault, epoch, got_notes, got_rest, sent, linked_at, last_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)")
      .bind(1, peer).bind(2, l.vault).bind(3, l.epoch).bind(4, l.got_notes).bind(5, l.got_rest).bind(6, l.sent).bind(7, l.linked_at).bind(8, l.last_at).run();
}

void SyncStore::forget(const std::string& peer, bool keep_link) {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  for (const char* t : {"sync_base", "sync_todo", "sync_problems", "sync_peers"})
    if (!keep_link || std::string(t) != "sync_peers") Stmt(db_, (std::string("DELETE FROM ") + t + " WHERE peer = ?").c_str()).bind(1, peer).run();
  tx.commit();
}

std::optional<SyncBase> SyncStore::base(const std::string& peer, const std::string& key) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT mine, theirs, value, at FROM sync_base WHERE peer = ? AND key = ?");
  s.bind(1, peer).bind(2, key);
  if (!s.step()) return std::nullopt;
  json v = json::parse(s.col_text(2), nullptr, false);
  return SyncBase{s.col_text(0), s.col_text(1), v.is_discarded() ? json() : v, s.col_int(3)};
}

void SyncStore::set_base_locked(const std::string& peer, const std::string& key, const std::optional<SyncBase>& b) {
  if (!b) {
    Stmt(db_, "DELETE FROM sync_base WHERE peer = ? AND key = ?").bind(1, peer).bind(2, key).run();
    return;
  }
  Stmt(db_, "INSERT OR REPLACE INTO sync_base(peer, key, mine, theirs, value, at) VALUES (?, ?, ?, ?, ?, ?)")
      .bind(1, peer).bind(2, key).bind(3, b->mine).bind(4, b->theirs).bind(5, dump(b->value)).bind(6, now_ms()).run();
  remember_text_locked(key, b->value);
}

void SyncStore::remember_text_locked(const std::string& key, const json& value) {
  if (key.rfind("note:", 0) != 0 || !value.is_object()) return;
  Stmt many(db_, "SELECT COUNT(*) FROM sync_peers");
  many.step();
  if (many.col_int(0) < 2) return;
  const std::string title = value["title"], content = value["content"];
  Stmt(db_, "INSERT OR REPLACE INTO sync_texts(key, hash, at, title, content) VALUES (?, ?, ?, ?, ?)")
      .bind(1, key).bind(2, text_hash(title, content)).bind(3, now_ms()).bind(4, title).bind(5, content).run();
  Stmt(db_, "DELETE FROM sync_texts WHERE key = ?1 AND hash NOT IN (SELECT hash FROM sync_texts WHERE key = ?1 ORDER BY at DESC LIMIT 20)").bind(1, key).run();
}

void SyncStore::handed_out(const std::string& peer, const std::string& key, const SyncThing& t) {
  std::lock_guard lock(s_.mu_);
  remember_text_locked(key, t.value);
  Stmt(db_, "UPDATE sync_base SET mine = 'told' WHERE peer = ? AND key = ?").bind(1, peer).bind(2, key).run();
}

void SyncStore::tidy() {
  std::lock_guard lock(s_.mu_);
  Tx tx(db_);
  // What was deleted for good must not live on in here.
  db_.exec(R"sql(
    CREATE TEMP TABLE IF NOT EXISTS sync_live (key TEXT PRIMARY KEY);
    DELETE FROM sync_live;
    INSERT OR IGNORE INTO sync_live SELECT 'note:' || uid FROM notes UNION SELECT 'note:' || uid FROM deleted_notes;
    DELETE FROM sync_texts WHERE key NOT IN (SELECT key FROM sync_live);
    UPDATE sync_base SET value = 'null' WHERE key >= 'note:' AND key < 'note;' AND value != 'null' AND key NOT IN (SELECT key FROM sync_live);
  )sql");
  tx.commit();
}

void SyncStore::set_base(const std::string& peer, const std::string& key, const std::optional<SyncBase>& b) {
  std::lock_guard lock(s_.mu_);
  set_base_locked(peer, key, b);
}

std::vector<std::string> SyncStore::todo(const std::string& peer) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT key FROM sync_todo WHERE peer = ?");
  s.bind(1, peer);
  std::vector<std::string> out;
  while (s.step()) out.push_back(s.col_text(0));
  return out;
}

void SyncStore::set_todo(const std::string& peer, const std::string& key, bool on) {
  std::lock_guard lock(s_.mu_);
  Stmt(db_, on ? "INSERT OR IGNORE INTO sync_todo(peer, key) VALUES (?, ?)" : "DELETE FROM sync_todo WHERE peer = ? AND key = ?").bind(1, peer).bind(2, key).run();
}

std::vector<std::pair<std::string, std::string>> SyncStore::problems(const std::string& peer) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT key, why FROM sync_problems WHERE peer = ? LIMIT 100");
  s.bind(1, peer);
  std::vector<std::pair<std::string, std::string>> out;
  while (s.step()) out.emplace_back(s.col_text(0), s.col_text(1));
  return out;
}

void SyncStore::set_problem(const std::string& peer, const std::string& key, const std::string& why) {
  std::lock_guard lock(s_.mu_);
  if (why.empty()) Stmt(db_, "DELETE FROM sync_problems WHERE peer = ? AND key = ?").bind(1, peer).bind(2, key).run();
  else Stmt(db_, "INSERT OR REPLACE INTO sync_problems(peer, key, why) VALUES (?, ?, ?)").bind(1, peer).bind(2, key).bind(3, why).run();
}

std::vector<NoteSummary> SyncStore::conflicts() {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT n.id, n.title, n.updated_at, COALESCE(v.path, ''), n.created_at FROM notes n LEFT JOIN vault_files v ON v.note_id = n.id "
              "WHERE n.uid IN (SELECT note_uid FROM sync_copies) OR n.content LIKE '%\"kind\":\"conflict\"%' ORDER BY n.updated_at DESC LIMIT 200");
  std::vector<NoteSummary> out;
  while (s.step()) out.push_back({s.col_int(0), s.col_text(1), s.col_int(2), s.col_text(3), s.col_int(4)});
  return out;
}

void SyncStore::mark_copy(const std::string& uid) {
  std::lock_guard lock(s_.mu_);
  Stmt(db_, "INSERT OR IGNORE INTO sync_copies(note_uid) VALUES (?)").bind(1, uid).run();
}

std::vector<std::string> SyncStore::canvas_copies() {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT substr(note_uid, 8) FROM sync_copies WHERE note_uid LIKE 'canvas:%' LIMIT 200");
  std::vector<std::string> out;
  while (s.step()) out.push_back(s.col_text(0));
  return out;
}

void SyncStore::unmark_canvas(const std::string& path) {
  std::lock_guard lock(s_.mu_);
  Stmt(db_, "DELETE FROM sync_copies WHERE note_uid = ?").bind(1, "canvas:" + path).run();
}

bool SyncStore::is_copy(int64_t note_id) {
  std::lock_guard lock(s_.mu_);
  Stmt s(db_, "SELECT 1 FROM sync_copies WHERE note_uid = (SELECT uid FROM notes WHERE id = ?)");
  return s.bind(1, note_id).step();
}

void SyncStore::unmark_copy(int64_t note_id) {
  std::lock_guard lock(s_.mu_);
  Stmt(db_, "DELETE FROM sync_copies WHERE note_uid = (SELECT uid FROM notes WHERE id = ?)").bind(1, note_id).run();
}
