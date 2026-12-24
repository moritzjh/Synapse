#include "portable.hpp"
#include "note_store.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>

#include "content.hpp"
#include "wikilinks.hpp"

using json = nlohmann::json;

namespace {

constexpr int kSchemaVersion = 7;
constexpr const char* kUnlikePairs = "SELECT x.id, y.id FROM unlike u JOIN notes x ON x.uid = u.a AND x.uid != '' "
                                     "JOIN notes y ON y.uid = u.b AND y.uid != '' WHERE u.active";

int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

int64_t local_day_start(int64_t ms) {
  std::time_t t = ms / 1000;
  std::tm tm{};
  localtime_r(&t, &tm);
  tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
  return static_cast<int64_t>(std::mktime(&tm)) * 1000;
}

// Turns free user input into a safe FTS5 query: every token is quoted and
// prefix-matched, so "vect dat" finds "vector database".
std::string to_fts_query(const std::string& input) {
  std::istringstream in(input);
  std::string tok, out;
  while (in >> tok) {
    std::string esc;
    for (char c : tok) {
      if (c == '"') esc += "\"\"";
      else esc += c;
    }
    if (!out.empty()) out += ' ';
    out += '"' + esc + "\"*";
  }
  return out;
}

constexpr const char* kCardColumns = R"sql(
  c.id, c.note_id, n.title, c.kind, c.front, c.data,
  c.state, c.stability, c.difficulty, c.due, c.last_review, c.reps, c.lapses,
  (SELECT MIN(e.date) FROM exams e JOIN exam_notes en ON en.exam_id = e.id
   WHERE en.note_id = c.note_id AND e.date > CAST(strftime('%s', 'now') AS INTEGER) * 1000) AS exam_date,
  n.uid, c.key
)sql";

}  // namespace

NoteStore::NoteStore(const std::string& db_path) : db_(db_path) {
  migrate();
  history_.migrate();
  create_mock_exam_tables();
  Tx tx(db_);
  history_.prune(now_ms());
  tx.commit();
}

int64_t NoteStore::changes() {
  std::lock_guard lock(mu_);
  return db_.changes();
}

NoteStore::Bulk::Bulk(NoteStore& store) : store_(store) {
  std::lock_guard lock(store_.mu_);
  tx_ = std::make_unique<Tx>(store_.db_);
}

NoteStore::Bulk::~Bulk() {
  try {
    std::lock_guard lock(store_.mu_);
    finish();
  } catch (const std::exception& e) {
    std::cerr << "database: " << e.what() << "\n";
  }
}

void NoteStore::Bulk::one_more() {
  if (++count_ % 200) return;
  std::lock_guard lock(store_.mu_);
  finish();
  tx_ = std::make_unique<Tx>(store_.db_);
}

void NoteStore::Bulk::finish() {
  const auto tx = std::move(tx_);  // rolled back if this fails
  if (tx) tx->commit();
}

void NoteStore::migrate() {
  int version = 0;
  {
    Stmt s(db_, "PRAGMA user_version");
    if (s.step()) version = static_cast<int>(s.col_int(0));
  }
  if (version >= kSchemaVersion) return;

  Tx tx(db_);
  if (version < 2) migrate_v2();
  if (version < 3) {
    db_.exec(R"sql(
      CREATE TABLE IF NOT EXISTS exams (
        id         INTEGER PRIMARY KEY,
        name       TEXT NOT NULL,
        date       INTEGER NOT NULL,
        created_at INTEGER NOT NULL
      );
      CREATE TABLE IF NOT EXISTS exam_notes (
        exam_id INTEGER NOT NULL REFERENCES exams(id) ON DELETE CASCADE,
        note_id INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
        PRIMARY KEY (exam_id, note_id)
      );
      CREATE INDEX IF NOT EXISTS exam_notes_note ON exam_notes(note_id);

      -- Markdown file each note is mirrored to, and the hash of what was last
      -- written/read, to tell our own writes from edits made in other apps.
      CREATE TABLE IF NOT EXISTS vault_files (
        note_id INTEGER PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE,
        path    TEXT NOT NULL UNIQUE,
        hash    TEXT NOT NULL,
        mtime   INTEGER NOT NULL
      );
    )sql");
  }
  if (version < 4) {
    db_.exec(R"sql(
      -- Colour and icon (emoji) of vault folders, keyed by folder path.
      CREATE TABLE IF NOT EXISTS folder_meta (
        path  TEXT PRIMARY KEY,
        color TEXT NOT NULL DEFAULT '',
        icon  TEXT NOT NULL DEFAULT ''
      );
    )sql");
  }
  if (version < 5) {
    db_.exec(R"sql(
      -- "Explain it" attempts: how much of a note the user could reproduce from memory.
      CREATE TABLE IF NOT EXISTS explain_attempts (
        id      INTEGER PRIMARY KEY,
        note_id INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
        ts      INTEGER NOT NULL,
        score   REAL NOT NULL
      );
      CREATE INDEX IF NOT EXISTS explain_attempts_note ON explain_attempts(note_id, ts);
    )sql");
  }
  if (version < 6) {
    db_.exec(R"sql(
      -- Embedding of each flashcard (question + answer), to find cards that are easy to mix up.
      -- `text` is what was embedded: a changed card is re-embedded.
      CREATE TABLE IF NOT EXISTS card_embeddings (
        card_id INTEGER PRIMARY KEY REFERENCES cards(id) ON DELETE CASCADE,
        model   TEXT NOT NULL,
        text    TEXT NOT NULL,
        vec     BLOB NOT NULL
      );
    )sql");
  }
  if (version < 7) {
    db_.exec(R"sql(
      -- Notes the user does not find similar, by their ids that never change (a < b). `active` = 0: taken back,
      -- which has to be known when another device still has it.
      CREATE TABLE IF NOT EXISTS unlike (
        a      TEXT NOT NULL,
        b      TEXT NOT NULL,
        active INTEGER NOT NULL,
        at     INTEGER NOT NULL,
        PRIMARY KEY (a, b)
      ) WITHOUT ROWID;
    )sql");
  }
  db_.exec(("PRAGMA user_version = " + std::to_string(kSchemaVersion)).c_str());
  tx.commit();
}

void NoteStore::migrate_v2() {
  db_.exec(R"sql(
    CREATE TABLE IF NOT EXISTS notes (
      id         INTEGER PRIMARY KEY,
      title      TEXT NOT NULL,
      content    TEXT NOT NULL DEFAULT '',
      created_at INTEGER NOT NULL,
      updated_at INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS notes_title ON notes(title COLLATE NOCASE);

    -- Outgoing [[wikilinks]] by target title, resolved at query time so a
    -- link starts working as soon as the target note is created.
    CREATE TABLE IF NOT EXISTS wikilinks (
      source_id    INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
      target_title TEXT NOT NULL COLLATE NOCASE,
      PRIMARY KEY (source_id, target_title)
    );
    CREATE INDEX IF NOT EXISTS wikilinks_target ON wikilinks(target_title);
  )sql");

  // v1 indexed the raw content; v2 stores rich JSON and indexes its plain text.
  bool has_text = false;
  {
    Stmt s(db_, "SELECT 1 FROM pragma_table_info('notes') WHERE name = 'text'");
    has_text = s.step();
  }
  if (!has_text) db_.exec("ALTER TABLE notes ADD COLUMN text TEXT NOT NULL DEFAULT ''");

  db_.exec(R"sql(
    DROP TRIGGER IF EXISTS notes_ai;
    DROP TRIGGER IF EXISTS notes_ad;
    DROP TRIGGER IF EXISTS notes_au;
    DROP TABLE IF EXISTS notes_fts;
    CREATE VIRTUAL TABLE notes_fts USING fts5(
      title, text, content='notes', content_rowid='id',
      tokenize='unicode61 remove_diacritics 2'
    );
    CREATE TRIGGER notes_ai AFTER INSERT ON notes BEGIN
      INSERT INTO notes_fts(rowid, title, text) VALUES (new.id, new.title, new.text);
    END;
    CREATE TRIGGER notes_ad AFTER DELETE ON notes BEGIN
      INSERT INTO notes_fts(notes_fts, rowid, title, text) VALUES ('delete', old.id, old.title, old.text);
    END;
    CREATE TRIGGER notes_au AFTER UPDATE ON notes BEGIN
      INSERT INTO notes_fts(notes_fts, rowid, title, text) VALUES ('delete', old.id, old.title, old.text);
      INSERT INTO notes_fts(rowid, title, text) VALUES (new.id, new.title, new.text);
    END;

    CREATE TABLE IF NOT EXISTS embeddings (
      note_id INTEGER PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE,
      model   TEXT NOT NULL,
      version INTEGER NOT NULL,
      vec     BLOB NOT NULL
    );

    -- Undirected similarity edges, stored once with a < b.
    CREATE TABLE IF NOT EXISTS semantic_links (
      a     INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
      b     INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
      score REAL NOT NULL,
      PRIMARY KEY (a, b)
    );
    CREATE INDEX IF NOT EXISTS semantic_links_b ON semantic_links(b);

    CREATE TABLE IF NOT EXISTS cards (
      id          INTEGER PRIMARY KEY,
      note_id     INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
      key         TEXT NOT NULL,
      kind        TEXT NOT NULL,
      front       TEXT NOT NULL,
      data        TEXT NOT NULL,
      position    INTEGER NOT NULL,
      created_at  INTEGER NOT NULL,
      state       INTEGER NOT NULL DEFAULT 0,
      stability   REAL NOT NULL DEFAULT 0,
      difficulty  REAL NOT NULL DEFAULT 0,
      due         INTEGER NOT NULL DEFAULT 0,
      last_review INTEGER NOT NULL DEFAULT 0,
      reps        INTEGER NOT NULL DEFAULT 0,
      lapses      INTEGER NOT NULL DEFAULT 0,
      UNIQUE (note_id, key)
    );
    CREATE INDEX IF NOT EXISTS cards_due ON cards(state, due);

    CREATE TABLE IF NOT EXISTS review_log (
      id           INTEGER PRIMARY KEY,
      card_id      INTEGER NOT NULL REFERENCES cards(id) ON DELETE CASCADE,
      ts           INTEGER NOT NULL,
      rating       INTEGER NOT NULL,
      state_before INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS review_log_ts ON review_log(ts);
  )sql");

  // Re-derive text, links and cards for notes written by older versions.
  std::vector<std::pair<int64_t, std::string>> existing;
  {
    Stmt s(db_, "SELECT id, content FROM notes");
    while (s.step()) existing.emplace_back(s.col_int(0), s.col_text(1));
  }
  for (const auto& [id, content] : existing) index_note(id, content);
}

// Derives everything that depends on note content: plain text (FTS),
// wikilinks and flashcards. Caller holds the lock and a transaction.
std::string NoteStore::index_note(int64_t id, const std::string& content, const std::string& uid) {
  json doc = parse_content(content);
  std::string text = plain_text(doc);
  Stmt(db_, "UPDATE notes SET text = ? WHERE id = ?").bind(1, text).bind(2, id).run();

  Stmt(db_, "DELETE FROM wikilinks WHERE source_id = ?").bind(1, id).run();
  Stmt ins(db_, "INSERT OR IGNORE INTO wikilinks(source_id, target_title) VALUES (?, ?)");
  for (const auto& target : extract_wikilinks(text)) {
    ins.bind(1, id).bind(2, target).run();
    ins.reset();
  }

  // Cards keep their review history as long as their key (kind + front) stays.
  std::map<std::string, int64_t> old;
  {
    Stmt s(db_, "SELECT key, id FROM cards WHERE note_id = ?");
    s.bind(1, id);
    while (s.step()) old[s.col_text(0)] = s.col_int(1);
  }
  int64_t t = now_ms();
  Stmt upd(db_, "UPDATE cards SET kind = ?, front = ?, data = ?, position = ? WHERE id = ?");
  Stmt add(db_, R"sql(
    INSERT OR IGNORE INTO cards(note_id, key, kind, front, data, position, created_at, due)
    VALUES (?, ?, ?, ?, ?, ?, ?, ?)
  )sql");
  const bool remembers = !uid.empty() && history_.remembers(uid);
  int64_t pos = 0;
  for (const auto& c : extract_cards(doc)) {
    std::string data = c.data.dump();
    if (auto it = old.find(c.key); it != old.end()) {
      upd.bind(1, c.kind).bind(2, c.front).bind(3, data).bind(4, pos).bind(5, it->second).run();
      upd.reset();
      old.erase(it);
    } else {
      add.bind(1, id).bind(2, c.key).bind(3, c.kind).bind(4, c.front).bind(5, data).bind(6, pos).bind(7, t).bind(8, t)
          .run();
      add.reset();
      // a question that was here before continues where it was
      if (remembers && sqlite3_changes(db_.handle()) > 0) history_.recall_card(db_.last_insert_id(), uid, c.key);
    }
    ++pos;
  }
  Stmt del(db_, "DELETE FROM cards WHERE id = ?");
  for (const auto& [_, card_id] : old) {
    if (!uid.empty()) history_.remember_card(card_id, uid);
    del.bind(1, card_id).run();
    del.reset();
  }
  return text;
}

std::vector<int64_t> NoteStore::containing(const std::string& text) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT id FROM notes WHERE instr(content, ?) > 0 ORDER BY id");
  s.bind(1, text);
  std::vector<int64_t> out;
  while (s.step()) out.push_back(s.col_int(0));
  return out;
}

std::vector<NoteSummary> NoteStore::list() {
  std::lock_guard lock(mu_);
  Stmt s(db_, R"sql(
    SELECT n.id, n.title, n.updated_at, COALESCE(v.path, ''), n.created_at
    FROM notes n LEFT JOIN vault_files v ON v.note_id = n.id ORDER BY n.updated_at DESC
  )sql");
  std::vector<NoteSummary> out;
  while (s.step()) out.push_back({s.col_int(0), s.col_text(1), s.col_int(2), s.col_text(3), s.col_int(4)});
  return out;
}

std::map<int64_t, int64_t> NoteStore::content_sizes() {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT id, length(CAST(content AS BLOB)) FROM notes");
  std::map<int64_t, int64_t> out;
  while (s.step()) out[s.col_int(0)] = s.col_int(1);
  return out;
}

int64_t NoteStore::next_id_locked() {
  Stmt s(db_, "SELECT MAX((SELECT COALESCE(MAX(id), 0) FROM notes), (SELECT COALESCE(MAX(note_id), 0) FROM deleted_notes)) + 1");
  s.step();
  return s.col_int(0);
}

std::optional<Note> NoteStore::get_locked(int64_t id) {
  Stmt s(db_, "SELECT id, title, content, created_at, updated_at FROM notes WHERE id = ?");
  s.bind(1, id);
  if (!s.step()) return std::nullopt;
  return Note{s.col_int(0), s.col_text(1), s.col_text(2), s.col_int(3), s.col_int(4)};
}

std::optional<Note> NoteStore::get(int64_t id) {
  std::lock_guard lock(mu_);
  return get_locked(id);
}

std::optional<NoteText> NoteStore::text_locked(int64_t id) {
  Stmt s(db_, "SELECT uid, title, content, text, created_at, updated_at FROM notes WHERE id = ?");
  s.bind(1, id);
  if (!s.step()) return std::nullopt;
  return NoteText{s.col_text(0), s.col_text(1), s.col_text(2), s.col_text(3), s.col_int(4), s.col_int(5)};
}

Note NoteStore::create(const std::string& title, const std::string& content, const std::string& uid) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  int64_t t = now_ms();
  Stmt(db_, "INSERT INTO notes(title, content, created_at, updated_at, uid, id) VALUES (?, ?, ?, ?, ?, ?)")
      .bind(1, title).bind(2, content).bind(3, t).bind(4, t).bind(5, uid).bind(6, next_id_locked()).run();
  int64_t id = db_.last_insert_id();
  index_note(id, content, uid);
  if (!uid.empty()) history_.undeleted(id, uid);
  tx.commit();
  return Note{id, title, content, t, t};
}

std::optional<Note> NoteStore::update(int64_t id, const std::string& title, const std::string& content, const SaveInfo& info) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  auto old = text_locked(id);
  if (!old) return std::nullopt;
  if (info.expect && old->updated_at != info.expect) {
    *info.stale = true;
    return std::nullopt;
  }
  int64_t now = std::max(now_ms(), old->updated_at + 1);  // names this text, see SaveInfo::base
  while (history_.version_at(old->uid, now)) ++now;
  Stmt(db_, "UPDATE notes SET title = ?, content = ?, updated_at = ? WHERE id = ?")
      .bind(1, title).bind(2, content).bind(3, now).bind(4, id).run();
  history_.saved(*old, title, content, index_note(id, content, old->uid), info, now);
  tx.commit();
  wrote_locked(*old, now, info.editor);
  return Note{id, title, content, old->created_at, now};
}

bool NoteStore::remove(int64_t id, const std::string& trash, const std::string& batch) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  auto old = text_locked(id);
  if (!old) return false;
  std::string path;
  {
    Stmt s(db_, "SELECT path FROM vault_files WHERE note_id = ?");
    s.bind(1, id);
    if (s.step()) path = s.col_text(0);
  }
  std::vector<int64_t> cards;
  {
    Stmt s(db_, "SELECT id FROM cards WHERE note_id = ? AND reps > 0");
    s.bind(1, id);
    while (s.step()) cards.push_back(s.col_int(0));
  }
  for (int64_t c : cards) history_.remember_card(c, old->uid);
  history_.deleted(id, *old, path, trash, batch, now_ms());
  Stmt(db_, "DELETE FROM notes WHERE id = ?").bind(1, id).run();
  tx.commit();
  return true;
}

// ---- history and trash ------------------------------------------------------------

std::string NoteStore::uid(int64_t id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT uid FROM notes WHERE id = ?");
  s.bind(1, id);
  return s.step() ? s.col_text(0) : "";
}

int64_t NoteStore::id_of(const std::string& uid) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT id FROM notes WHERE uid = ?");
  s.bind(1, uid);
  return s.step() ? s.col_int(0) : 0;
}

std::vector<Version> NoteStore::versions(int64_t id) {
  const std::string note = uid(id);
  std::lock_guard lock(mu_);
  return note.empty() ? std::vector<Version>{} : history_.list(note);
}

std::optional<std::pair<Version, std::string>> NoteStore::version(int64_t id, int64_t version) {
  const std::string note = uid(id);
  std::lock_guard lock(mu_);
  std::string content;
  auto v = history_.get(note, version, content);
  if (!v) return std::nullopt;
  return std::pair{*v, content};
}

int64_t NoteStore::keep_version(int64_t id, const std::string& reason) {
  std::lock_guard lock(mu_);
  auto n = text_locked(id);
  if (!n) return 0;
  Tx tx(db_);
  const int64_t v = history_.keep(*n, reason, now_ms());
  history_.thin(n->uid, now_ms());
  tx.commit();
  return v;
}

void NoteStore::wrote_locked(const NoteText& old, int64_t now, const std::string& editor) {
  const auto w = last_writer_.find(old.uid);
  remember_locked({old.uid, old.title, old.content, w != last_writer_.end() && w->second.first == old.updated_at ? w->second.second : "", old.updated_at});
  last_writer_[old.uid] = {now, editor};
}

void NoteStore::remember_locked(Recent r) {
  recent_bytes_ += r.content.size();
  recent_.push_back(std::move(r));
  while (recent_bytes_ > kMaxRecent) {
    recent_bytes_ -= recent_.front().content.size();
    recent_.pop_front();
  }
}

NoteStore::Before NoteStore::text_before_others(int64_t id, int64_t at, const std::string& editor) {
  std::lock_guard lock(mu_);
  auto now = text_locked(id);
  if (!now || !at || now->updated_at == at) return {};
  if (!editor.empty()) {
    if (const auto w = last_writer_.find(now->uid); w != last_writer_.end() && w->second == std::pair(now->updated_at, editor)) return {};
    // What this window wrote last is what it goes on from, also if it never heard that it was saved.
    const Recent* from = nullptr;
    bool seen = false;
    for (const auto& r : recent_) {
      if (r.uid != now->uid || r.at < at) continue;
      seen = true;
      if ((r.at == at || r.editor == editor) && (!from || r.at > from->at)) from = &r;
    }
    if (from) return {true, NoteText{now->uid, from->title, from->content, "", 0, from->at}};
    if (!seen) return before_sync_locked(*now, at);
  }
  Before b = before_sync_locked(*now, at);
  if (editor.empty() || b.other) return b;
  return {true, version_locked(now->uid, at)};
}

std::optional<NoteText> NoteStore::version_locked(const std::string& uid, int64_t at) {
  NoteText t{uid, "", "", "", 0, at};
  const auto v = history_.get(uid, history_.version_at(uid, at), t.content);
  if (!v) return std::nullopt;
  t.title = v->title;
  return t;
}

// Versions are kept with the reason of the change that followed them.
NoteStore::Before NoteStore::before_sync_locked(const NoteText& now, int64_t at) {
  Stmt s(db_, "SELECT 1 FROM note_versions WHERE note_uid = ? AND at >= ? AND reason IN ('sync', 'typed')");
  s.bind(1, now.uid).bind(2, at);
  if (!s.step()) return {};
  return {true, version_locked(now.uid, at)};
}

int64_t NoteStore::keep_typed(int64_t id, const std::string& title, const std::string& content, const std::string& editor) {
  std::lock_guard lock(mu_);
  auto n = text_locked(id);
  if (!n) return 0;
  Tx tx(db_);
  n->title = title, n->content = content, ++n->updated_at;
  while (history_.version_at(n->uid, n->updated_at)) ++n->updated_at;
  history_.keep(*n, "typed", now_ms());
  tx.commit();
  remember_locked({n->uid, title, content, editor, n->updated_at});
  return n->updated_at;
}

std::string NoteStore::keep_in_trash(int64_t id, const std::string& title, const std::string& content) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  std::string uid;
  int64_t version = 0;
  {
    Stmt s(db_, "SELECT uid, version FROM deleted_notes WHERE note_id = ? AND NOT EXISTS (SELECT 1 FROM notes WHERE id = note_id OR uid = deleted_notes.uid) ORDER BY at DESC LIMIT 1");
    s.bind(1, id);
    if (!s.step()) return "";
    uid = s.col_text(0), version = s.col_int(1);
  }
  std::string last;
  if (const auto v = history_.get(uid, version, last); v && v->title == title && last == content) return uid;
  const int64_t now = now_ms();
  const int64_t kept = history_.keep({uid, title, content, "", 0, now}, "typed", now);
  Stmt(db_, "UPDATE deleted_notes SET version = ?, title = ? WHERE uid = ?").bind(1, kept).bind(2, title).bind(3, uid).run();
  history_.thin(uid, now);
  tx.commit();
  return uid;
}

std::vector<DeletedNote> NoteStore::trash() {
  std::lock_guard lock(mu_);
  return history_.trash();
}

std::optional<std::pair<DeletedNote, std::string>> NoteStore::trashed(const std::string& uid) {
  std::lock_guard lock(mu_);
  auto d = history_.trashed(uid);
  std::string content;
  if (!d || !history_.get(uid, d->version, content)) return std::nullopt;
  return std::pair{*d, content};
}

std::string NoteStore::uid_of_returning(int64_t note_id, const std::string& title) {
  std::lock_guard lock(mu_);
  return history_.uid_of_returning(note_id, title);
}

void NoteStore::purge(const std::string& uid) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  if (history_.trashed(uid)) history_.purge(uid);
  tx.commit();
}

void NoteStore::log_folder(const std::string& op, const std::string& from, const std::string& to) {
  std::lock_guard lock(mu_);
  history_.log_folder(op, from, to);
}

std::vector<Change> NoteStore::changes(int64_t since, int limit) {
  std::lock_guard lock(mu_);
  return history_.changes(since, limit);
}

void NoteStore::prune_history(int64_t now, int64_t max_bytes) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  history_.prune(now, max_bytes);
  tx.commit();
}

int64_t NoteStore::history_bytes() {
  std::lock_guard lock(mu_);
  return history_.bytes();
}

std::vector<SearchHit> NoteStore::search(const std::string& query, int limit) {
  std::string fts = to_fts_query(query);
  if (fts.empty()) return {};
  std::lock_guard lock(mu_);
  Stmt s(db_, R"sql(
    SELECT rowid, title, snippet(notes_fts, 1, '<b>', '</b>', '…', 12)
    FROM notes_fts WHERE notes_fts MATCH ? ORDER BY bm25(notes_fts, 5.0, 1.0) LIMIT ?
  )sql");
  s.bind(1, fts).bind(2, static_cast<int64_t>(limit));
  std::vector<SearchHit> out;
  while (s.step()) out.push_back({s.col_int(0), s.col_text(1), s.col_text(2)});
  return out;
}

std::vector<NoteSummary> NoteStore::backlinks(int64_t id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, R"sql(
    SELECT DISTINCT n.id, n.title, n.updated_at
    FROM notes target
    JOIN wikilinks w ON w.target_title = target.title COLLATE NOCASE
    JOIN notes n ON n.id = w.source_id
    WHERE target.id = ? AND n.id != target.id
    ORDER BY n.updated_at DESC
  )sql");
  s.bind(1, id);
  std::vector<NoteSummary> out;
  while (s.step()) out.push_back({s.col_int(0), s.col_text(1), s.col_int(2)});
  return out;
}

Graph NoteStore::graph() {
  std::lock_guard lock(mu_);
  Graph g;
  {
    Stmt s(db_, "SELECT n.id, n.title, n.updated_at, COALESCE(v.path, ''), n.created_at FROM notes n LEFT JOIN vault_files v ON v.note_id = n.id");
    while (s.step()) g.nodes.push_back({s.col_int(0), s.col_text(1), s.col_int(2), s.col_text(3), s.col_int(4)});
  }
  std::set<std::pair<int64_t, int64_t>> linked;
  {
    // If several notes share a title, links resolve to the oldest one.
    Stmt s(db_, R"sql(
      SELECT w.source_id, MIN(n.id)
      FROM wikilinks w JOIN notes n ON n.title = w.target_title COLLATE NOCASE
      GROUP BY w.source_id, w.target_title
    )sql");
    while (s.step()) {
      int64_t src = s.col_int(0), dst = s.col_int(1);
      if (src == dst) continue;
      g.edges.push_back({src, dst, "link", 1.0});
      linked.insert({std::min(src, dst), std::max(src, dst)});
    }
  }
  // Semantic edges are only shown where no explicit link exists, and the user did not object.
  {
    Stmt s(db_, kUnlikePairs);
    while (s.step()) linked.insert(std::minmax(s.col_int(0), s.col_int(1)));
  }
  Stmt s(db_, "SELECT a, b, score FROM semantic_links");
  while (s.step()) {
    int64_t a = s.col_int(0), b = s.col_int(1);
    if (!linked.count({a, b})) g.edges.push_back({a, b, "semantic", s.col_double(2)});
  }
  return g;
}

// ---- flashcards -------------------------------------------------------------

namespace {

// Restricts card queries to the notes of one exam (0 = all cards).
std::string sql_quote(const std::string& v) {
  std::string out = "'";
  for (char ch : v) out += ch == '\'' ? std::string("''") : std::string(1, ch);
  return out + "'";
}

// Restricts card queries to an exam and/or a part of the vault: a folder
// ("Uni/Bio") or a note ("Uni/Bio/Zelle.md", including its subpages in "Uni/Bio/Zelle/").
std::string scope_sql(const CardScope& scope) {
  std::string out;
  if (scope.exam_id)
    out += " AND c.note_id IN (SELECT note_id FROM exam_notes WHERE exam_id = " + std::to_string(scope.exam_id) + ")";
  if (!scope.path.empty()) {
    std::string dir = scope.path;
    if (dir.size() > 3 && dir.compare(dir.size() - 3, 3, ".md") == 0) dir.resize(dir.size() - 3);
    dir += "/";
    // length() counts characters like substr() does – a byte count would break on "Küche/"
    out += " AND c.note_id IN (SELECT note_id FROM vault_files WHERE path = " + sql_quote(scope.path) +
           " OR substr(path, 1, length(" + sql_quote(dir) + ")) = " + sql_quote(dir) + ")";
  }
  return out;
}

std::string card_select(const std::string& where) {
  return std::string("SELECT ") + kCardColumns + " FROM cards c JOIN notes n ON n.id = c.note_id WHERE " + where;
}

}  // namespace

// What a study session may use: never the cards of templates, they are only a pattern for other notes.
std::string NoteStore::in_scope(const CardScope& scope) { return scope_sql(scope) + without_templates_; }

void NoteStore::set_template_folders(const std::vector<std::string>& folders) {
  std::string sql;
  for (const auto& f : folders) {
    const std::string dir = sql_quote(f + "/");
    sql += " AND c.note_id NOT IN (SELECT note_id FROM vault_files WHERE substr(path, 1, length(" + dir + ")) = " + dir + ")";
  }
  std::lock_guard lock(mu_);
  without_templates_ = sql;
}

std::vector<Card> NoteStore::query_cards(Stmt& s) {
  std::vector<Card> out;
  while (s.step()) {
    Card c{s.col_int(0), s.col_int(1), s.col_text(2), s.col_text(3), s.col_text(4),
           json::parse(s.col_text(5), nullptr, false), {}, s.col_int(13), s.col_text(14), s.col_text(15)};
    c.sched.state = static_cast<fsrs::State>(s.col_int(6));
    c.sched.stability = s.col_double(7);
    c.sched.difficulty = s.col_double(8);
    c.sched.due = s.col_int(9);
    c.sched.last_review = s.col_int(10);
    c.sched.reps = static_cast<int>(s.col_int(11));
    c.sched.lapses = static_cast<int>(s.col_int(12));
    out.push_back(std::move(c));
  }
  return out;
}

std::vector<Card> NoteStore::note_cards(int64_t note_id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, (card_select("c.note_id = ?" + in_scope({})) + " ORDER BY c.position").c_str());
  s.bind(1, note_id);
  return query_cards(s);
}

std::optional<Card> NoteStore::card(int64_t id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, card_select("c.id = ?").c_str());
  s.bind(1, id);
  auto cards = query_cards(s);
  if (cards.empty()) return std::nullopt;
  return cards.front();
}

int NoteStore::new_introduced_today(int64_t now, const CardScope& scope) {
  Stmt s(db_, ("SELECT COUNT(DISTINCT r.card_id) FROM review_log r JOIN cards c ON c.id = r.card_id"
               " WHERE r.state_before = 0 AND r.ts >= ?" + in_scope(scope)).c_str());
  s.bind(1, local_day_start(now));
  s.step();
  return static_cast<int>(s.col_int(0));
}

// New cards of an exam that still have to be introduced today so that all of
// them have been seen at least a day before the exam.
int NoteStore::exam_new_quota(int64_t now, int64_t exam_id, int64_t exam_date) {
  Stmt s(db_, ("SELECT COUNT(*) FROM cards c WHERE c.state = 0" + in_scope({exam_id, ""})).c_str());
  s.step();
  int remaining = static_cast<int>(s.col_int(0));
  int done_today = new_introduced_today(now, {exam_id, ""});
  double days_left = double(exam_date - local_day_start(now)) / 86'400'000.0;
  int days = std::max(1, static_cast<int>(std::floor(days_left)) - 1);
  int per_day = static_cast<int>(std::ceil(double(remaining + done_today) / days));
  return std::max(0, per_day - done_today);
}

int NoteStore::new_limit(int64_t now, int new_per_day, const CardScope& scope) {
  // Studying a folder or note on purpose: introduce all of its new cards.
  if (!scope.path.empty()) return std::numeric_limits<int>::max() / 2;
  int64_t exam_id = scope.exam_id;
  int base = std::max(0, new_per_day - new_introduced_today(now, {}));
  int boost = 0;
  Stmt s(db_, exam_id ? "SELECT id, date FROM exams WHERE id = ? AND date > ?" : "SELECT id, date FROM exams WHERE ? = 0 AND date > ?");
  s.bind(1, exam_id).bind(2, now);
  std::vector<std::pair<int64_t, int64_t>> exams;
  while (s.step()) exams.emplace_back(s.col_int(0), s.col_int(1));
  for (const auto& [id, date] : exams) boost += exam_new_quota(now, id, date);
  return std::max(base, boost);
}

std::vector<Card> NoteStore::review_queue(int64_t now, int new_per_day, int limit, const CardScope& scope, int64_t ahead) {
  std::lock_guard lock(mu_);
  std::vector<Card> out;
  {
    // Cards of the nearest exam first, then by due date.
    Stmt s(db_, card_select("c.state != 0 AND c.due <= CASE c.state WHEN 2 THEN ?1 ELSE ?3 END" + in_scope(scope) +
                            " ORDER BY exam_date IS NULL, exam_date, c.due LIMIT ?2").c_str());
    s.bind(1, now).bind(2, static_cast<int64_t>(limit)).bind(3, now + ahead);
    out = query_cards(s);
  }
  int room = std::min<int>(new_limit(now, new_per_day, scope), limit - static_cast<int>(out.size()));
  if (room > 0) {
    Stmt s(db_, card_select("c.state = 0" + in_scope(scope) +
                            " ORDER BY exam_date IS NULL, exam_date, c.created_at, c.note_id, c.position LIMIT ?")
                    .c_str());
    s.bind(1, static_cast<int64_t>(room));
    for (auto& c : query_cards(s)) out.push_back(std::move(c));
  }
  return out;
}

std::optional<Card> NoteStore::review_card(int64_t id, fsrs::Rating rating, int64_t now, const fsrs::Params& params) {
  auto c = card(id);
  if (!c) return std::nullopt;
  fsrs::CardState next = fsrs::review(c->sched, rating, now, params, c->exam_date);

  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, R"sql(
    UPDATE cards SET state = ?, stability = ?, difficulty = ?, due = ?, last_review = ?, reps = ?, lapses = ?
    WHERE id = ?
  )sql")
      .bind(1, static_cast<int64_t>(next.state)).bind(2, next.stability).bind(3, next.difficulty)
      .bind(4, next.due).bind(5, next.last_review).bind(6, static_cast<int64_t>(next.reps))
      .bind(7, static_cast<int64_t>(next.lapses)).bind(8, id).run();
  Stmt(db_, "INSERT OR IGNORE INTO review_log(card_id, ts, rating, state_before) VALUES (?, ?, ?, ?)")
      .bind(1, id).bind(2, now).bind(3, static_cast<int64_t>(rating))
      .bind(4, static_cast<int64_t>(c->sched.state)).run();
  tx.commit();
  c->sched = next;
  return c;
}

bool NoteStore::start_with(int64_t id, const fsrs::CardState& p) {
  std::lock_guard lock(mu_);
  Stmt(db_, "UPDATE cards SET state = ?, stability = ?, difficulty = ?, due = ?, last_review = ?, reps = ?, lapses = ? WHERE id = ? AND state = 0 AND reps = 0")
      .bind(1, static_cast<int64_t>(p.state)).bind(2, p.stability).bind(3, p.difficulty).bind(4, p.due).bind(5, p.last_review)
      .bind(6, static_cast<int64_t>(p.reps)).bind(7, static_cast<int64_t>(p.lapses)).bind(8, id).run();
  return sqlite3_changes(db_.handle()) > 0;
}

ReviewStats NoteStore::review_stats(int64_t now, int new_per_day, const CardScope& scope) {
  std::lock_guard lock(mu_);
  ReviewStats st;
  {
    Stmt s(db_, ("SELECT COUNT(*), SUM(c.state != 0 AND c.due <= ?), SUM(c.state = 0) FROM cards c WHERE 1" +
                 in_scope(scope)).c_str());
    s.bind(1, now);
    s.step();
    st.total = static_cast<int>(s.col_int(0));
    st.due = static_cast<int>(s.col_int(1));
    st.new_available = std::min(static_cast<int>(s.col_int(2)), new_limit(now, new_per_day, scope));
  }
  Stmt s(db_, ("SELECT COUNT(*) FROM review_log r JOIN cards c ON c.id = r.card_id WHERE r.ts >= ?" +
               in_scope(scope)).c_str());
  s.bind(1, local_day_start(now));
  s.step();
  st.reviewed_today = static_cast<int>(s.col_int(0));
  return st;
}

// How well each note is known at time `at` (>= now). With `study_minutes` > 0 the days until then are
// simulated: every day the due cards are reviewed and new ones introduced, as far as the time budget goes.
// The simulation assumes every review is answered "Good" – an upper bound, not a promise.
std::vector<NoteMastery> NoteStore::note_mastery(int64_t now, int64_t at, int study_minutes) {
  constexpr int64_t kDay = 86'400'000;
  constexpr int kCardsPerMinute = 6;   // ~10 s per card
  constexpr int kNewPerDay = 20;
  at = std::clamp(at, now, now + 730 * kDay);

  std::vector<Card> cards;
  {
    std::lock_guard lock(mu_);
    Stmt s(db_, (card_select("1" + in_scope({})) + " ORDER BY c.note_id, c.position").c_str());
    cards = query_cards(s);
  }

  if (study_minutes > 0) {
    const int budget = study_minutes * kCardsPerMinute;
    std::vector<size_t> due;
    for (int64_t t = now; t + kDay <= at; t += kDay) {
      due.clear();
      for (size_t i = 0; i < cards.size(); ++i)
        if (cards[i].sched.state != fsrs::State::New && cards[i].sched.due <= t) due.push_back(i);
      std::sort(due.begin(), due.end(), [&](size_t x, size_t y) { return cards[x].sched.due < cards[y].sched.due; });
      int left = budget;
      for (size_t i : due) {
        if (left-- <= 0) break;
        cards[i].sched = fsrs::review(cards[i].sched, fsrs::Good, t, {}, cards[i].exam_date);
      }
      // a new card takes two answers on its first day (learning step after 10 minutes)
      int fresh = std::min(kNewPerDay, std::max(0, left) / 2);
      for (size_t i = 0; i < cards.size() && fresh > 0; ++i) {
        if (cards[i].sched.state != fsrs::State::New) continue;
        cards[i].sched = fsrs::review(cards[i].sched, fsrs::Good, t, {}, cards[i].exam_date);
        cards[i].sched = fsrs::review(cards[i].sched, fsrs::Good, t + 600'000, {}, cards[i].exam_date);
        --fresh;
      }
    }
  }

  std::vector<NoteMastery> out;
  double sum = 0;
  int studied = 0;
  auto finish = [&] {
    if (!out.empty()) out.back().retention = studied ? sum / studied : 0;
    sum = 0;
    studied = 0;
  };
  for (const auto& c : cards) {
    if (out.empty() || out.back().note_id != c.note_id) {
      finish();
      out.push_back({c.note_id});
    }
    NoteMastery& m = out.back();
    ++m.cards;
    if (c.sched.state == fsrs::State::New) {
      ++m.new_cards;
      continue;
    }
    if (c.sched.due <= at) ++m.due;
    sum += fsrs::retrievability_at(c.sched, at);
    ++studied;
  }
  finish();
  return out;
}

std::vector<Card> NoteStore::cards_in(const CardScope& scope) {
  std::lock_guard lock(mu_);
  Stmt s(db_, (card_select("1" + in_scope(scope)) + " ORDER BY c.note_id, c.position").c_str());
  return query_cards(s);
}

std::map<int64_t, CardEmbedding> NoteStore::card_embeddings(const std::string& model) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT card_id, text, vec FROM card_embeddings WHERE model = ?");
  s.bind(1, model);
  std::map<int64_t, CardEmbedding> out;
  while (s.step()) {
    std::string blob = s.col_blob(2);
    CardEmbedding e{s.col_text(1), std::vector<float>(blob.size() / sizeof(float))};
    std::memcpy(e.vec.data(), blob.data(), e.vec.size() * sizeof(float));
    out.emplace(s.col_int(0), std::move(e));
  }
  return out;
}

void NoteStore::save_card_embedding(int64_t card_id, const std::string& model, const CardEmbedding& e) {
  std::lock_guard lock(mu_);
  // the card may have been deleted while it was being embedded
  Stmt(db_, "INSERT OR REPLACE INTO card_embeddings(card_id, model, text, vec) SELECT id, ?, ?, ? FROM cards WHERE id = ?")
      .bind(1, model).bind(2, e.text).bind_blob(3, e.vec.data(), e.vec.size() * sizeof(float)).bind(4, card_id).run();
}

std::optional<std::pair<int64_t, double>> NoteStore::last_explain_attempt(int64_t note_id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT ts, score FROM explain_attempts WHERE note_id = ? ORDER BY ts DESC LIMIT 1");
  s.bind(1, note_id);
  if (!s.step()) return std::nullopt;
  return std::make_pair(s.col_int(0), s.col_double(1));
}

void NoteStore::add_explain_attempt(int64_t note_id, int64_t ts, double score) {
  std::lock_guard lock(mu_);
  Stmt(db_, "INSERT OR IGNORE INTO explain_attempts(note_id, ts, score) VALUES (?, ?, ?)").bind(1, note_id).bind(2, ts).bind(3, score).run();
}

// ---- folder colour / icon -------------------------------------------------------

std::vector<FolderMeta> NoteStore::folder_meta() {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT path, color, icon FROM folder_meta ORDER BY path");
  std::vector<FolderMeta> out;
  while (s.step()) out.push_back({s.col_text(0), s.col_text(1), s.col_text(2)});
  return out;
}

void NoteStore::set_folder_meta(const FolderMeta& m) {
  std::lock_guard lock(mu_);
  if (m.color.empty() && m.icon.empty()) {
    Stmt(db_, "DELETE FROM folder_meta WHERE path = ?").bind(1, m.path).run();
    return;
  }
  Stmt(db_, "INSERT OR REPLACE INTO folder_meta(path, color, icon) VALUES (?, ?, ?)")
      .bind(1, m.path).bind(2, m.color).bind(3, m.icon).run();
}

void NoteStore::move_folder_meta(const std::string& from, const std::string& to) {
  std::lock_guard lock(mu_);
  Stmt(db_, R"sql(
    UPDATE OR REPLACE folder_meta SET path = ? || substr(path, length(?) + 1)
    WHERE path = ? OR substr(path, 1, length(?) + 1) = ? || '/'
  )sql")
      .bind(1, to).bind(2, from).bind(3, from).bind(4, from).bind(5, from).run();
}

void NoteStore::remove_folder_meta(const std::string& path) {
  std::lock_guard lock(mu_);
  Stmt(db_, "DELETE FROM folder_meta WHERE path = ? OR substr(path, 1, length(?) + 1) = ? || '/'")
      .bind(1, path).bind(2, path).bind(3, path).run();
}

// ---- exams --------------------------------------------------------------------

void NoteStore::set_exam_notes(int64_t exam_id, const std::vector<int64_t>& note_ids) {
  Stmt(db_, "DELETE FROM exam_notes WHERE exam_id = ?").bind(1, exam_id).run();
  Stmt ins(db_, "INSERT OR IGNORE INTO exam_notes(exam_id, note_id) SELECT ?, id FROM notes WHERE id = ?");
  for (int64_t n : note_ids) {
    ins.bind(1, exam_id).bind(2, n).run();
    ins.reset();
  }
}

std::optional<Exam> NoteStore::exam_locked(int64_t id) {
  Stmt s(db_, "SELECT id, name, date FROM exams WHERE id = ?");
  s.bind(1, id);
  if (!s.step()) return std::nullopt;
  Exam e{s.col_int(0), s.col_text(1), s.col_int(2), {}};
  Stmt n(db_, "SELECT note_id FROM exam_notes WHERE exam_id = ? ORDER BY note_id");
  n.bind(1, id);
  while (n.step()) e.note_ids.push_back(n.col_int(0));
  return e;
}

Exam NoteStore::create_exam(const std::string& name, int64_t date, const std::vector<int64_t>& note_ids) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, "INSERT INTO exams(name, date, created_at) VALUES (?, ?, ?)").bind(1, name).bind(2, date).bind(3, now_ms()).run();
  int64_t id = db_.last_insert_id();
  set_exam_notes(id, note_ids);
  tx.commit();
  return *exam_locked(id);
}

std::optional<Exam> NoteStore::update_exam(int64_t id, const std::string& name, int64_t date,
                                           const std::vector<int64_t>& note_ids) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, "UPDATE exams SET name = ?, date = ? WHERE id = ?").bind(1, name).bind(2, date).bind(3, id).run();
  if (sqlite3_changes(db_.handle()) == 0) return std::nullopt;
  set_exam_notes(id, note_ids);
  tx.commit();
  return exam_locked(id);
}

bool NoteStore::delete_exam(int64_t id) {
  std::lock_guard lock(mu_);
  Stmt(db_, "DELETE FROM exams WHERE id = ?").bind(1, id).run();
  return sqlite3_changes(db_.handle()) > 0;
}

std::optional<Exam> NoteStore::exam(int64_t id) {
  std::lock_guard lock(mu_);
  return exam_locked(id);
}

std::vector<Exam> NoteStore::list_exams() {
  std::vector<int64_t> ids;
  std::lock_guard lock(mu_);
  {
    Stmt s(db_, "SELECT id FROM exams ORDER BY date");
    while (s.step()) ids.push_back(s.col_int(0));
  }
  std::vector<Exam> out;
  for (int64_t id : ids) out.push_back(*exam_locked(id));
  return out;
}

ExamProgress NoteStore::exam_progress(const Exam& e, int64_t now) {
  std::lock_guard lock(mu_);
  ExamProgress p;
  Stmt s(db_, card_select("1" + in_scope({e.id, ""})).c_str());
  double sum = 0;
  for (const auto& c : query_cards(s)) {
    ++p.cards;
    if (c.sched.state == fsrs::State::New) ++p.new_cards;
    else if (c.sched.due <= now) ++p.due;
    // Recall expected on exam day if no further review happens.
    double r = fsrs::retrievability_at(c.sched, std::max(now, e.date));
    sum += r;
    if (r >= 0.9) ++p.mastered;
  }
  p.predicted_retention = p.cards ? sum / p.cards : 0;
  if (e.date > now) p.new_today = std::min(p.new_cards, exam_new_quota(now, e.id, e.date));
  return p;
}

// ---- vault ------------------------------------------------------------------

std::vector<VaultEntry> NoteStore::vault_entries() {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT note_id, path, hash, mtime FROM vault_files");
  std::vector<VaultEntry> out;
  while (s.step()) out.push_back({s.col_int(0), s.col_text(1), s.col_text(2), s.col_int(3)});
  return out;
}

std::optional<VaultEntry> NoteStore::vault_entry(int64_t note_id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT note_id, path, hash, mtime FROM vault_files WHERE note_id = ?");
  s.bind(1, note_id);
  if (!s.step()) return std::nullopt;
  return VaultEntry{s.col_int(0), s.col_text(1), s.col_text(2), s.col_int(3)};
}

int64_t NoteStore::vault_owner(const std::string& path) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT note_id FROM vault_files WHERE path = ?");
  s.bind(1, path);
  return s.step() ? s.col_int(0) : 0;
}

void NoteStore::set_vault_entry(const VaultEntry& e) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, "DELETE FROM vault_files WHERE path = ? AND note_id != ?").bind(1, e.path).bind(2, e.note_id).run();
  // not INSERT OR REPLACE: a changed path has to show up as an update (change log)
  Stmt(db_, "INSERT INTO vault_files(note_id, path, hash, mtime) VALUES (?, ?, ?, ?) "
            "ON CONFLICT(note_id) DO UPDATE SET path = excluded.path, hash = excluded.hash, mtime = excluded.mtime")
      .bind(1, e.note_id).bind(2, e.path).bind(3, e.hash).bind(4, e.mtime).run();
  tx.commit();
}

void NoteStore::remove_vault_entry(int64_t note_id) {
  std::lock_guard lock(mu_);
  Stmt(db_, "DELETE FROM vault_files WHERE note_id = ?").bind(1, note_id).run();
}

// ---- embeddings ---------------------------------------------------------------

std::vector<int64_t> NoteStore::stale_embeddings(const std::string& model) {
  std::lock_guard lock(mu_);
  Stmt s(db_, R"sql(
    SELECT n.id FROM notes n LEFT JOIN embeddings e ON e.note_id = n.id
    WHERE e.note_id IS NULL OR e.model != ? OR e.version != n.updated_at
  )sql");
  s.bind(1, model);
  std::vector<int64_t> out;
  while (s.step()) out.push_back(s.col_int(0));
  return out;
}

std::optional<EmbedJob> NoteStore::embed_job(int64_t id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT updated_at, title, text FROM notes WHERE id = ?");
  s.bind(1, id);
  if (!s.step()) return std::nullopt;
  return EmbedJob{id, s.col_int(0), s.col_text(1) + "\n" + s.col_text(2)};
}

bool NoteStore::save_embedding(int64_t id, const std::string& model, int64_t version, const std::vector<float>& vec) {
  std::lock_guard lock(mu_);
  {
    Stmt s(db_, "SELECT updated_at FROM notes WHERE id = ?");
    s.bind(1, id);
    if (!s.step() || s.col_int(0) != version) return false;
  }
  Stmt s(db_, "INSERT OR REPLACE INTO embeddings(note_id, model, version, vec) VALUES (?, ?, ?, ?)");
  s.bind(1, id).bind(2, model).bind(3, version).bind_blob(4, vec.data(), vec.size() * sizeof(float)).run();
  return true;
}

std::vector<std::pair<int64_t, std::vector<float>>> NoteStore::load_embeddings(const std::string& model) {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT note_id, vec FROM embeddings WHERE model = ?");
  s.bind(1, model);
  std::vector<std::pair<int64_t, std::vector<float>>> out;
  while (s.step()) {
    std::string blob = s.col_blob(1);
    std::vector<float> v(blob.size() / sizeof(float));
    std::memcpy(v.data(), blob.data(), v.size() * sizeof(float));
    out.emplace_back(s.col_int(0), std::move(v));
  }
  return out;
}

void NoteStore::set_semantic_links(int64_t id, const std::vector<std::pair<int64_t, float>>& neighbors) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, "DELETE FROM semantic_links WHERE a = ? OR b = ?").bind(1, id).bind(2, id).run();
  Stmt ins(db_, "INSERT OR REPLACE INTO semantic_links(a, b, score) VALUES (?, ?, ?)");
  for (const auto& [other, score] : neighbors) {
    if (other == id) continue;
    ins.bind(1, std::min(id, other)).bind(2, std::max(id, other)).bind(3, static_cast<double>(score)).run();
    ins.reset();
  }
  tx.commit();
}

void NoteStore::replace_semantic_links(const std::vector<SemanticLink>& links) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, "DELETE FROM semantic_links").run();
  // a note may have been deleted since the links were computed
  Stmt ins(db_,
           "INSERT OR REPLACE INTO semantic_links(a, b, score) SELECT ?1, ?2, ?3 "
           "WHERE EXISTS (SELECT 1 FROM notes WHERE id = ?1) AND EXISTS (SELECT 1 FROM notes WHERE id = ?2)");
  for (const auto& l : links) {
    ins.bind(1, std::min(l.a, l.b)).bind(2, std::max(l.a, l.b)).bind(3, static_cast<double>(l.score)).run();
    ins.reset();
  }
  tx.commit();
}

std::vector<std::pair<int64_t, int64_t>> NoteStore::link_pairs() {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT DISTINCT w.source_id, n.id FROM wikilinks w JOIN notes n ON n.title = w.target_title COLLATE NOCASE WHERE n.id != w.source_id");
  std::vector<std::pair<int64_t, int64_t>> out;
  while (s.step()) out.emplace_back(s.col_int(0), s.col_int(1));
  return out;
}

std::set<int64_t> NoteStore::linked(int64_t id) {
  std::set<int64_t> out;
  for (const auto& n : backlinks(id)) out.insert(n.id);
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT n.id FROM wikilinks w JOIN notes n ON n.title = w.target_title COLLATE NOCASE WHERE w.source_id = ?");
  s.bind(1, id);
  while (s.step()) out.insert(s.col_int(0));
  return out;
}

bool NoteStore::set_unlike(int64_t id, int64_t other, bool active) {
  std::lock_guard lock(mu_);
  auto uid_of = [&](int64_t note) {
    Stmt s(db_, "SELECT uid FROM notes WHERE id = ?");
    s.bind(1, note);
    return s.step() ? s.col_text(0) : std::string();
  };
  std::string a = uid_of(id), b = uid_of(other);
  if (a.empty() || b.empty() || a == b) return false;
  if (b < a) std::swap(a, b);
  Tx tx(db_);
  // later than what is there, even if the clock of another device is ahead
  Stmt(db_, "INSERT INTO unlike(a, b, active, at) VALUES (?1, ?2, ?3, ?4) "
            "ON CONFLICT(a, b) DO UPDATE SET active = ?3, at = MAX(?4, at + 1)")
      .bind(1, a).bind(2, b).bind(3, int64_t{active}).bind(4, now_ms()).run();
  if (active) Stmt(db_, "DELETE FROM semantic_links WHERE a = ? AND b = ?").bind(1, std::min(id, other)).bind(2, std::max(id, other)).run();
  tx.commit();
  return true;
}

std::vector<std::pair<int64_t, int64_t>> NoteStore::unlike_pairs() {
  std::lock_guard lock(mu_);
  Stmt s(db_, kUnlikePairs);
  std::vector<std::pair<int64_t, int64_t>> out;
  while (s.step()) out.emplace_back(s.col_int(0), s.col_int(1));
  return out;
}

std::vector<Unlike> NoteStore::unlike() {
  std::lock_guard lock(mu_);
  Stmt s(db_, "SELECT a, b, active, at FROM unlike ORDER BY a, b");
  std::vector<Unlike> out;
  while (s.step()) out.push_back({s.col_text(0), s.col_text(1), s.col_int(2) != 0, s.col_int(3)});
  return out;
}

bool NoteStore::merge_unlike(const std::vector<Unlike>& theirs) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  bool changed = false;
  Stmt s(db_, "INSERT INTO unlike(a, b, active, at) VALUES (?1, ?2, ?3, ?4) ON CONFLICT(a, b) DO UPDATE SET active = ?3, at = ?4 "
              "WHERE ?4 > at OR (?4 = at AND ?3 > active)");
  for (const auto& u : theirs) {
    s.bind(1, u.a).bind(2, u.b).bind(3, int64_t{u.active}).bind(4, u.at).run();
    changed |= sqlite3_changes(db_.handle()) > 0;
    s.reset();
  }
  tx.commit();
  return changed;
}

std::vector<Neighbor> NoteStore::titles_for(const std::vector<std::pair<int64_t, float>>& scored) {
  std::lock_guard lock(mu_);
  std::vector<Neighbor> out;
  Stmt s(db_, "SELECT title FROM notes WHERE id = ?");
  for (const auto& [id, score] : scored) {
    s.bind(1, id);
    if (s.step()) out.push_back({id, s.col_text(0), score});
    s.reset();
  }
  return out;
}
