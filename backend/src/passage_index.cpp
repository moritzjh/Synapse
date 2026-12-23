#include "passage_index.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

#include "content.hpp"
#include "settings.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

constexpr int kVersion = 1;  // raise it when passages are cut differently: the index is then rebuilt
constexpr int64_t kDebounceMs = 1500;
constexpr int64_t kPdfCheckMs = 3000;
constexpr size_t kCandidates = 60;  // of each search, before merging
constexpr double kRankBase = 60;    // reciprocal rank fusion: score = 1 / (60 + rank)
constexpr double kContextWeight = 0.5;
constexpr float kFewWords = 0.34f;  // a third of the question's words may be there by chance

int64_t steady_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// What the model reads: a passage alone often does not say what it is about.
std::string embed_text(const std::string& title, const std::string& path, const std::string& text) {
  return title + "\n" + (path.empty() ? "" : path + "\n") + text;
}

std::vector<int8_t> to_bytes(const std::vector<float>& v) {
  float top = 0;
  for (float x : v) top = std::max(top, std::abs(x));
  std::vector<int8_t> out(v.size());
  if (top > 0)
    for (size_t i = 0; i < v.size(); ++i) out[i] = static_cast<int8_t>(std::lround(v[i] / top * 127));
  return out;
}

int32_t dot(const std::vector<int8_t>& a, const std::vector<int8_t>& b) {
  int32_t s = 0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) s += int32_t(a[i]) * b[i];
  return s;
}

float norm(const std::vector<int8_t>& v) { return std::max(1.f, std::sqrt(static_cast<float>(dot(v, v)))); }

// Every term or its stem as a prefix, any of them: the ranking (bm25) prefers passages with many and rare ones.
std::string fts_query(const std::vector<std::string>& terms) {
  std::string out;
  auto add = [&](const std::string& t) { out += (out.empty() ? "" : " OR ") + ('"' + t + "\"*"); };
  for (const auto& t : terms) {
    if (t.size() < 3) {  // "pi", "ph": as whole words
      out += (out.empty() ? "" : " OR ") + ('"' + t + '"');
      continue;
    }
    add(t);
    if (const std::string s = term_stem(t); s != t) add(s);
  }
  return out;
}

std::set<std::string> word_set(const std::string& text) {
  std::set<std::string> out;
  std::string word;
  for (char c : fold_case(text) + " ") {
    const auto u = static_cast<unsigned char>(c);
    if (u >= 0x80 || std::isalnum(u)) word += c;
    else if (!word.empty()) out.insert(std::move(word)), word.clear();
  }
  return out;
}

float coverage(const std::vector<std::string>& terms, const PassageIndex::Hit& h) {
  if (terms.empty()) return 0;
  const std::string text = fold_case(h.title + "\n" + h.passage.path + "\n" + h.passage.text);
  const auto n = std::count_if(terms.begin(), terms.end(), [&](const auto& t) { return text.find(term_stem(t)) != std::string::npos; });
  return static_cast<float>(n) / static_cast<float>(terms.size());
}

// A note imported from a PDF and the PDF itself say the same: show it once.
bool same_text(const std::set<std::string>& a, const std::set<std::string>& b) {
  const auto& small = a.size() < b.size() ? a : b;
  const auto& large = a.size() < b.size() ? b : a;
  if (small.size() < 8) return a == b;
  const auto shared = std::count_if(small.begin(), small.end(), [&](const auto& w) { return large.count(w) > 0; });
  return static_cast<double>(shared) >= 0.85 * static_cast<double>(small.size());
}

std::string clean_label(std::string s) {
  // "Original-PDF: Skript.pdf" is how the import names its link
  if (const size_t p = s.find(": "); p != std::string::npos && fold_case(s.substr(0, p)).find("pdf") != std::string::npos) s = s.substr(p + 2);
  if (fold_case(s).ends_with(".pdf")) s.resize(s.size() - 4);
  return s;
}

}  // namespace

PassageIndex::PassageIndex(NoteStore& store, SemanticIndex& semantic, const std::string& db_path, fs::path attachments, ImageText image_text)
    : store_(store), semantic_(semantic), attachments_(std::move(attachments)), image_text_(std::move(image_text)) {
  try {
    open(db_path);
  } catch (const std::exception& e) {
    // nothing in here is lost by starting over
    std::cerr << "search index is damaged, building it again: " << e.what() << "\n";
    db_.reset();
    std::error_code ec;
    for (const char* end : {"", "-wal", "-shm"}) fs::remove(paths::from(db_path + end), ec);
    open(db_path);
  }
  thread_ = std::thread([this] { worker(); });
}

PassageIndex::~PassageIndex() {
  {
    std::lock_guard lock(queue_mu_);
    stop_ = true;
  }
  queue_cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void PassageIndex::open(const std::string& path) {
  db_ = std::make_unique<Db>(path);
  int version = 0;
  {
    Stmt s(*db_, "PRAGMA user_version");
    if (s.step()) version = static_cast<int>(s.col_int(0));
  }
  if (version == kVersion) {
    Stmt(*db_, "SELECT COUNT(*) FROM passages").step();
    return;
  }
  Tx tx(*db_);
  db_->exec(R"sql(
    DROP TABLE IF EXISTS passages_fts;
    DROP TABLE IF EXISTS passages;
    DROP TABLE IF EXISTS sources;
    DROP TABLE IF EXISTS pdf_links;
    CREATE TABLE sources (
      id          INTEGER PRIMARY KEY AUTOINCREMENT,
      kind        TEXT NOT NULL,             -- 'note' or 'pdf'
      ref         TEXT NOT NULL,             -- note id or file name
      version     TEXT NOT NULL,             -- updated_at of the note; size and time of the file
      title       TEXT NOT NULL DEFAULT '',
      status      TEXT NOT NULL DEFAULT 'ok',
      pages       INTEGER NOT NULL DEFAULT 0,
      empty_pages INTEGER NOT NULL DEFAULT 0,
      UNIQUE (kind, ref)
    );
    CREATE TABLE passages (
      id        INTEGER PRIMARY KEY AUTOINCREMENT,  -- never reused: a vector must not end up at another text
      source_id INTEGER NOT NULL REFERENCES sources(id) ON DELETE CASCADE,
      page      INTEGER NOT NULL,
      title     TEXT NOT NULL,
      heading   TEXT NOT NULL,
      path      TEXT NOT NULL,
      anchor    TEXT NOT NULL,
      text      TEXT NOT NULL,
      model     TEXT NOT NULL DEFAULT '',
      vec       BLOB
    );
    CREATE INDEX passages_source ON passages(source_id);
    CREATE VIRTUAL TABLE passages_fts USING fts5(
      title, path, text, content='passages', content_rowid='id', tokenize='unicode61 remove_diacritics 2'
    );
    CREATE TRIGGER passages_ai AFTER INSERT ON passages BEGIN
      INSERT INTO passages_fts(rowid, title, path, text) VALUES (new.id, new.title, new.path, new.text);
    END;
    CREATE TRIGGER passages_ad AFTER DELETE ON passages BEGIN
      INSERT INTO passages_fts(passages_fts, rowid, title, path, text) VALUES ('delete', old.id, old.title, old.path, old.text);
    END;
    -- Which notes link to which PDF, and what they call it.
    CREATE TABLE pdf_links (
      note_id INTEGER NOT NULL,
      pdf     TEXT NOT NULL,
      label   TEXT NOT NULL,
      PRIMARY KEY (note_id, pdf)
    );
  )sql");
  db_->exec(("PRAGMA user_version = " + std::to_string(kVersion)).c_str());
  tx.commit();
}

// ---- keeping up to date -----------------------------------------------------------

void PassageIndex::note_changed(int64_t id) {
  {
    std::lock_guard lock(queue_mu_);
    queue_[id] = steady_ms() + kDebounceMs;
  }
  queue_cv_.notify_all();
}

void PassageIndex::note_removed(int64_t id) {
  // the worker sees that the note is gone
  {
    std::lock_guard lock(queue_mu_);
    queue_[id] = 0;
  }
  queue_cv_.notify_all();
}

void PassageIndex::worker() {
  auto guarded = [](const char* what, auto&& f) {
    try {
      f();
    } catch (const std::exception& e) {
      std::cerr << what << " failed: " << e.what() << "\n";
    }
  };
  guarded("comparing the search index with the notes", [&] { sync_notes(); });
  std::unique_lock lock(queue_mu_);
  synced_ = true;
  while (!stop_) {
    auto next = std::min_element(queue_.begin(), queue_.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    const int64_t wait = next == queue_.end() ? 2000 : next->second - steady_ms();
    if (next != queue_.end() && wait <= 0) {
      const int64_t id = next->first;
      queue_.erase(next);
      lock.unlock();
      guarded("indexing a note", [&] { index_note(id); });
      lock.lock();
      continue;
    }
    lock.unlock();
    bool more = false;
    guarded("embedding a passage", [&] { more = embed_next(); });
    lock.lock();
    // a breath between two passages, so whoever waits for the model or the database gets it
    if (!stop_) queue_cv_.wait_for(lock, std::chrono::milliseconds(more ? 2 : std::clamp<int64_t>(wait, 1, 2000)));
  }
}

void PassageIndex::sync_notes() {
  std::map<std::string, std::string> known;
  {
    std::lock_guard lock(mu_);
    Stmt s(*db_, "SELECT ref, version FROM sources WHERE kind = 'note'");
    while (s.step()) known[s.col_text(0)] = s.col_text(1);
    sync_pdfs();
  }
  std::lock_guard lock(queue_mu_);
  for (const auto& n : store_.list()) {
    const std::string ref = std::to_string(n.id);
    auto it = known.find(ref);
    if (it == known.end() || it->second != std::to_string(n.updated_at)) queue_.emplace(n.id, 0);
    if (it != known.end()) known.erase(it);
  }
  for (const auto& [ref, _] : known) queue_.emplace(std::stoll(ref), 0);  // deleted meanwhile
}

void PassageIndex::index_note(int64_t id) {
  const std::string ref = std::to_string(id);
  auto note = store_.get(id);
  if (!note) {
    std::lock_guard lock(mu_);
    Stmt(*db_, "DELETE FROM pdf_links WHERE note_id = ?").bind(1, id).run();
    Stmt s(*db_, "SELECT id FROM sources WHERE kind = 'note' AND ref = ?");
    s.bind(1, ref);
    if (s.step()) {
      const int64_t source = s.col_int(0);
      s.reset();
      remove_source(source);
    }
    return;
  }
  const json doc = parse_content(note->content);
  const auto passages = split_note(doc, image_text_);
  const auto links = linked_pdfs(doc);

  std::lock_guard lock(mu_);
  Tx tx(*db_);
  Stmt(*db_, "INSERT INTO sources(kind, ref, version, title) VALUES ('note', ?1, ?2, ?3) "
             "ON CONFLICT(kind, ref) DO UPDATE SET version = ?2, title = ?3")
      .bind(1, ref).bind(2, std::to_string(note->updated_at)).bind(3, note->title).run();
  int64_t source = 0;
  {
    Stmt s(*db_, "SELECT id FROM sources WHERE kind = 'note' AND ref = ?");
    s.bind(1, ref);
    if (s.step()) source = s.col_int(0);
  }
  store_passages(source, note->title, passages);
  Stmt(*db_, "DELETE FROM pdf_links WHERE note_id = ?").bind(1, id).run();
  for (const auto& [pdf, label] : links)
    Stmt(*db_, "INSERT OR IGNORE INTO pdf_links(note_id, pdf, label) VALUES (?, ?, ?)")
        .bind(1, id).bind(2, pdf).bind(3, clean_label(label)).run();
  tx.commit();
  load_vectors(source);
}

void PassageIndex::store_passages(int64_t source, const std::string& title, const std::vector<Passage>& passages) {
  struct Known {
    std::string model, vec;
  };
  std::map<std::string, Known> known;
  {
    Stmt s(*db_, "SELECT title, path, text, model, vec FROM passages WHERE source_id = ? AND model != ''");
    s.bind(1, source);
    while (s.step()) known[embed_text(s.col_text(0), s.col_text(1), s.col_text(2))] = {s.col_text(3), s.col_blob(4)};
  }
  Stmt(*db_, "DELETE FROM passages WHERE source_id = ?").bind(1, source).run();
  Stmt add(*db_, "INSERT INTO passages(source_id, page, title, heading, path, anchor, text, model, vec) VALUES (?,?,?,?,?,?,?,?,?)");
  for (const auto& p : passages) {
    add.bind(1, source).bind(2, int64_t{p.page}).bind(3, title).bind(4, p.heading).bind(5, p.path).bind(6, p.anchor).bind(7, p.text);
    auto it = known.find(embed_text(title, p.path, p.text));
    add.bind(8, it == known.end() ? std::string_view("") : std::string_view(it->second.model));
    if (it != known.end()) add.bind_blob(9, it->second.vec.data(), it->second.vec.size());
    add.run();
    add.reset();
  }
}

void PassageIndex::remove_source(int64_t source) {
  Stmt(*db_, "DELETE FROM passages WHERE source_id = ?").bind(1, source).run();
  Stmt(*db_, "DELETE FROM sources WHERE id = ?").bind(1, source).run();
  vectors_.erase(source);
}

// Reads the vectors of one source (0 = of all) and queues what has none for the current model.
void PassageIndex::load_vectors(int64_t source) {
  if (source) vectors_.erase(source);
  else vectors_.clear(), to_embed_.clear();
  if (model_.empty()) return;
  Stmt s(*db_, source ? "SELECT id, source_id, model, vec FROM passages WHERE source_id = ? ORDER BY id DESC"
                      : "SELECT id, source_id, model, vec FROM passages ORDER BY id DESC");
  if (source) s.bind(1, source);
  while (s.step()) {
    const int64_t id = s.col_int(0);
    if (s.col_text(2) != model_) {
      // what was just written comes first, a long backlog waits
      if (source) to_embed_.push_front(id);
      else to_embed_.push_back(id);
      continue;
    }
    const std::string blob = s.col_blob(3);
    std::vector<int8_t> v(blob.begin(), blob.end());
    const float n = norm(v);
    vectors_[s.col_int(1)].push_back({id, n, std::move(v)});
  }
  if (source) return tell_semantic(source);
  std::vector<int64_t> sources;
  for (const auto& [id, _] : vectors_) sources.push_back(id);
  for (int64_t id : sources) tell_semantic(id);
}

// The vectors of a note's passages, once all are there. They also tell which notes are similar.
void PassageIndex::tell_semantic(int64_t source) {
  if (model_.empty()) return;
  const auto& v = vectors_[source];
  Stmt s(*db_, "SELECT ref, (SELECT COUNT(*) FROM passages WHERE source_id = ?1) FROM sources WHERE id = ?1 AND kind = 'note'");
  s.bind(1, source);
  if (!s.step() || s.col_int(1) != static_cast<int64_t>(v.size())) return;
  std::vector<std::vector<int8_t>> all;
  for (const auto& p : v) all.push_back(p.v);
  semantic_.set_passages(std::stoll(s.col_text(0)), model_, std::move(all));
}

std::optional<std::pair<Passage, Passage>> PassageIndex::closest(int64_t note, int64_t other) {
  std::vector<int64_t> ids[2];
  std::vector<std::vector<int8_t>> v[2];
  {
    std::lock_guard lock(mu_);
    for (int i : {0, 1}) {
      Stmt s(*db_, "SELECT id FROM sources WHERE kind = 'note' AND ref = ?");
      const std::string ref = std::to_string(i ? other : note);
      s.bind(1, ref);
      const auto found = s.step() ? vectors_.find(s.col_int(0)) : vectors_.end();
      if (found == vectors_.end() || found->second.empty()) return std::nullopt;
      for (const auto& p : found->second) ids[i].push_back(p.passage), v[i].push_back(p.v);
    }
  }
  const auto best = semantic_.closest(v[0], v[1]);
  auto read = [&](int64_t id) {
    Stmt s(*db_, "SELECT heading, path, anchor, text FROM passages WHERE id = ?");
    s.bind(1, id);
    Passage p;
    if (s.step()) p.heading = s.col_text(0), p.path = s.col_text(1), p.anchor = s.col_text(2), p.text = s.col_text(3);
    return p;
  };
  std::lock_guard lock(mu_);
  std::pair out{read(ids[0][best.first]), read(ids[1][best.second])};
  if (out.first.text.empty() || out.second.text.empty()) return std::nullopt;  // changed meanwhile
  return out;
}

void PassageIndex::load_model(const std::string& model) {
  std::lock_guard lock(mu_);
  model_ = model;
  load_vectors();
}

// Embeds one passage. False when there is nothing to do right now.
bool PassageIndex::embed_next() {
  const std::string model = semantic_.model();
  if (model != model_) load_model(model);  // only this thread changes model_
  // the links between notes come first, and searches before anything else
  if (model.empty() || searching_ > 0 || semantic_.pending() > 0) return false;

  int64_t id = 0;
  std::string text;
  {
    std::lock_guard lock(mu_);
    if (to_embed_.empty()) {
      semantic_.passages_done();
      return false;
    }
    id = to_embed_.front();
    to_embed_.pop_front();
    Stmt s(*db_, "SELECT title, path, text FROM passages WHERE id = ?");
    s.bind(1, id);
    if (!s.step()) return true;  // replaced meanwhile
    text = embed_text(s.col_text(0), s.col_text(1), s.col_text(2));
  }
  const auto vecs = semantic_.embed_all({text});
  if (vecs.empty() || semantic_.model() != model) return true;  // switched meanwhile, load_model() queues it again
  auto v = to_bytes(vecs[0]);

  std::lock_guard lock(mu_);
  Stmt(*db_, "UPDATE passages SET model = ?, vec = ? WHERE id = ?").bind(1, model).bind_blob(2, v.data(), v.size()).bind(3, id).run();
  Stmt s(*db_, "SELECT source_id FROM passages WHERE id = ?");
  s.bind(1, id);
  const float n = norm(v);
  if (s.step()) {
    const int64_t source = s.col_int(0);
    vectors_[source].push_back({id, n, std::move(v)});
    tell_semantic(source);
  }
  return true;
}

PassageIndex::Progress PassageIndex::pending() {
  Progress p;
  {
    std::lock_guard lock(queue_mu_);
    p.notes = queue_.size() + (synced_ ? 0 : 1);
  }
  std::lock_guard lock(mu_);
  p.passages = to_embed_.size();
  return p;
}

// ---- PDFs --------------------------------------------------------------------------

void PassageIndex::sync_pdfs() {
  pdfs_checked_ = steady_ms();
  std::map<std::string, std::pair<int64_t, std::string>> known;
  {
    Stmt s(*db_, "SELECT ref, id, version FROM sources WHERE kind = 'pdf'");
    while (s.step()) known[s.col_text(0)] = {s.col_int(1), s.col_text(2)};
  }
  std::error_code ec;
  for (fs::directory_iterator it(attachments_, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = paths::str(it->path().filename());
    if (!fold_case(name).ends_with(".pdf") || name[0] == '.') continue;
    if (json(name).dump(-1, ' ', false, json::error_handler_t::replace) != json(name).dump(-1, ' ', false, json::error_handler_t::ignore)) continue;  // not UTF-8
    std::error_code e2;
    if (!it->is_regular_file(e2)) continue;
    const auto size = it->file_size(e2);
    const auto time = it->last_write_time(e2);
    if (e2) continue;
    const std::string version = std::to_string(size) + "-" + std::to_string(static_cast<long long>(time.time_since_epoch().count()));  // 128 bits wide on macOS
    auto k = known.find(name);
    if (k == known.end()) {
      Stmt(*db_, "INSERT INTO sources(kind, ref, version, status) VALUES ('pdf', ?, ?, 'new')").bind(1, name).bind(2, version).run();
      continue;
    }
    if (k->second.second != version) {
      Stmt(*db_, "DELETE FROM passages WHERE source_id = ?").bind(1, k->second.first).run();
      Stmt(*db_, "UPDATE sources SET version = ?, status = 'new', pages = 0, empty_pages = 0 WHERE id = ?")
          .bind(1, version).bind(2, k->second.first).run();
      vectors_.erase(k->second.first);
    }
    known.erase(k);
  }
  if (ec) return;  // the folder could not be read to the end: do not forget anything
  for (const auto& [_, k] : known) remove_source(k.first);
}

static bool has_text(const std::vector<Passage>& page) {
  size_t letters = 0;
  for (const auto& p : page) letters += p.text.size();
  return letters >= 20;
}

bool PassageIndex::has_text(const std::string& page) { return ::has_text(split_page(page, 1)); }

bool PassageIndex::set_page_text(const std::string& name, int page, const std::string& text) {
  const auto passages = split_page(text, page);
  if (!::has_text(passages)) return false;
  std::lock_guard lock(mu_);
  Stmt s(*db_, "SELECT id, title, empty_pages FROM sources WHERE kind = 'pdf' AND ref = ? AND status IN ('ok', 'empty') AND pages >= ?");
  s.bind(1, name).bind(2, int64_t{page});
  if (!s.step()) return false;
  const int64_t source = s.col_int(0), empty = s.col_int(2);
  const std::string title = s.col_text(1);
  s.reset();
  Tx tx(*db_);
  Stmt known(*db_, "SELECT 1 FROM passages WHERE source_id = ? AND page = ? AND length(text) >= 20");
  const bool had_text = known.bind(1, source).bind(2, int64_t{page}).step();
  known.reset();
  Stmt(*db_, "DELETE FROM passages WHERE source_id = ? AND page = ?").bind(1, source).bind(2, int64_t{page}).run();
  Stmt add(*db_, "INSERT INTO passages(source_id, page, title, heading, path, anchor, text) VALUES (?, ?, ?, '', '', ?, ?)");
  for (const auto& p : passages) add.bind(1, source).bind(2, int64_t{page}).bind(3, title).bind(4, p.anchor).bind(5, p.text).run(), add.reset();
  Stmt(*db_, "UPDATE sources SET status = 'ok', empty_pages = ? WHERE id = ?").bind(1, std::max<int64_t>(0, empty - (had_text ? 0 : 1))).bind(2, source).run();
  tx.commit();
  load_vectors(source);
  queue_cv_.notify_all();
  return true;
}

void PassageIndex::read_again(const std::vector<std::string>& names) {
  std::lock_guard lock(mu_);
  for (const auto& name : names) Stmt(*db_, "UPDATE sources SET status = 'new' WHERE kind = 'pdf' AND ref = ?").bind(1, name).run();
}

std::vector<PassageIndex::Pdf> PassageIndex::pdfs() {
  std::lock_guard lock(mu_);
  sync_pdfs();
  std::map<std::string, std::vector<std::pair<int64_t, std::string>>> links;
  {
    Stmt s(*db_, "SELECT pdf, note_id, label FROM pdf_links ORDER BY note_id");
    while (s.step()) links[s.col_text(0)].emplace_back(s.col_int(1), s.col_text(2));
  }
  std::vector<Pdf> out;
  Stmt s(*db_, "SELECT ref, title, version, status, pages, empty_pages FROM sources WHERE kind = 'pdf' ORDER BY id");
  while (s.step()) {
    Pdf p{s.col_text(0), s.col_text(1), s.col_text(2), s.col_text(3), static_cast<int>(s.col_int(4)), static_cast<int>(s.col_int(5)), {}};
    for (const auto& [note, label] : links[p.name]) {
      p.notes.push_back(note);
      if (p.title.empty()) p.title = label;
    }
    if (p.title.empty()) p.title = p.name;
    out.push_back(std::move(p));
  }
  return out;
}

bool PassageIndex::set_pdf_text(const std::string& name, const std::string& version, const std::string& title,
                                const std::vector<std::string>& pages) {
  std::vector<Passage> passages;
  int empty = 0;
  for (size_t i = 0; i < pages.size(); ++i) {
    auto page = split_page(pages[i], static_cast<int>(i) + 1);
    if (!::has_text(page)) ++empty;
    std::move(page.begin(), page.end(), std::back_inserter(passages));
  }
  const bool scanned = !pages.empty() && empty == static_cast<int>(pages.size());
  if (scanned) passages.clear();

  std::lock_guard lock(mu_);
  sync_pdfs();
  Stmt s(*db_, "SELECT id FROM sources WHERE kind = 'pdf' AND ref = ? AND version = ?");
  s.bind(1, name).bind(2, version);
  if (!s.step()) return false;
  const int64_t source = s.col_int(0);
  s.reset();
  Tx tx(*db_);
  Stmt(*db_, "UPDATE sources SET title = ?, status = ?, pages = ?, empty_pages = ? WHERE id = ?")
      .bind(1, title).bind(2, std::string_view(pages.empty() ? "unreadable" : scanned ? "empty" : "ok"))
      .bind(3, static_cast<int64_t>(pages.size())).bind(4, int64_t{empty}).bind(5, source).run();
  store_passages(source, title, passages);
  tx.commit();
  load_vectors(source);
  queue_cv_.notify_all();
  return true;
}

std::vector<Passage> PassageIndex::pdf_passages(const std::string& name) {
  std::lock_guard lock(mu_);
  std::vector<Passage> out;
  Stmt s(*db_, "SELECT p.heading, p.path, p.anchor, p.text, p.page FROM passages p JOIN sources s ON s.id = p.source_id "
               "WHERE s.kind = 'pdf' AND s.ref = ? ORDER BY p.page, p.id");
  s.bind(1, name);
  while (s.step()) out.push_back({s.col_text(0), s.col_text(1), s.col_text(2), s.col_text(3), static_cast<int>(s.col_int(4))});
  return out;
}

// ---- search ------------------------------------------------------------------------

std::vector<PassageIndex::Hit> PassageIndex::search(const std::string& question, const std::string& context, const std::optional<Scope>& scope,
                                                    size_t limit, Mode mode) {
  struct Query {
    std::vector<std::string> terms;
    std::vector<int8_t> vec;
    double weight;
  };
  std::vector<Query> queries;
  std::string model;
  {
    struct Busy {
      std::atomic<int>& n;
      explicit Busy(std::atomic<int>& n) : n(n) { ++n; }
      ~Busy() { --n; }
    } busy(searching_);
    model = semantic_.model();
    for (const auto& [text, weight] : {std::pair{question, 1.0}, std::pair{context, kContextWeight}}) {
      if (text.find_first_not_of(" \t\r\n") == std::string::npos) continue;
      Query q{mode == Mode::semantic ? std::vector<std::string>{} : query_terms(text), {}, weight};
      if (mode != Mode::text) q.vec = to_bytes(semantic_.embed_query(text));
      queries.push_back(std::move(q));
    }
  }

  std::lock_guard lock(mu_);
  if (steady_ms() - pdfs_checked_ > kPdfCheckMs) sync_pdfs();
  struct Source {
    int64_t note = 0;
    std::string pdf, title;
  };
  std::unordered_map<int64_t, Source> sources;
  json ids = json::array();
  {
    Stmt s(*db_, "SELECT id, kind, ref, title FROM sources");
    while (s.step()) {
      Source src;
      const std::string ref = s.col_text(2);
      if (s.col_text(1) == "note") src.note = std::stoll(ref);
      else src.pdf = ref;
      if (scope && !(src.note ? scope->notes.count(src.note) : scope->pdfs.count(src.pdf))) continue;
      src.title = s.col_text(3);
      if (scope) ids.push_back(s.col_int(0));
      sources.emplace(s.col_int(0), std::move(src));
    }
  }
  if (sources.empty()) return {};

  std::unordered_map<int64_t, double> fused;
  std::unordered_map<int64_t, float> similarity;
  for (const auto& q : queries) {
    if (!q.terms.empty()) {
      Stmt s(*db_, scope ? "SELECT p.id FROM passages_fts f JOIN passages p ON p.id = f.rowid WHERE passages_fts MATCH ?1 "
                           "AND p.source_id IN (SELECT value FROM json_each(?3)) ORDER BY bm25(passages_fts, 2.0, 1.5, 1.0) LIMIT ?2"
                         : "SELECT rowid FROM passages_fts WHERE passages_fts MATCH ?1 ORDER BY bm25(passages_fts, 2.0, 1.5, 1.0) LIMIT ?2");
      s.bind(1, fts_query(q.terms)).bind(2, static_cast<int64_t>(kCandidates));
      if (scope) s.bind(3, ids.dump());
      for (int rank = 1; s.step(); ++rank) fused[s.col_int(0)] += q.weight / (kRankBase + rank);
    }
    if (!q.vec.empty() && model == model_) {
      std::vector<std::pair<float, int64_t>> best;
      const float qn = norm(q.vec);
      for (const auto& [source, vecs] : vectors_) {
        if (scope && !sources.count(source)) continue;
        for (const auto& v : vecs)
          if (v.v.size() == q.vec.size()) best.emplace_back(static_cast<float>(dot(q.vec, v.v)) / (qn * v.norm), v.passage);
      }
      const size_t k = std::min(kCandidates, best.size());
      std::partial_sort(best.begin(), best.begin() + static_cast<std::ptrdiff_t>(k), best.end(), std::greater<>());
      for (size_t i = 0; i < k; ++i) {
        fused[best[i].second] += q.weight / (kRankBase + 1 + static_cast<double>(i));
        auto& sim = similarity[best[i].second];
        sim = std::max(sim, best[i].first);
      }
    }
  }

  std::vector<std::pair<double, int64_t>> order;
  for (const auto& [id, score] : fused) order.emplace_back(score, id);
  std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });

  const float close = semantic_.link_threshold() - 0.03f;  // a question is never as close as another note
  std::vector<Hit> out;
  std::vector<std::set<std::string>> words;
  Stmt s(*db_, "SELECT source_id, page, heading, path, anchor, text FROM passages WHERE id = ?");
  for (const auto& [score, id] : order) {
    if (out.size() >= limit) break;
    s.reset();
    s.bind(1, id);
    if (!s.step()) continue;
    auto src = sources.find(s.col_int(0));
    if (src == sources.end()) continue;
    Hit h{src->second.note, src->second.pdf, src->second.title, {s.col_text(2), s.col_text(3), s.col_text(4), s.col_text(5), static_cast<int>(s.col_int(1))}, score, 0, 0, false};
    if (auto it = similarity.find(id); it != similarity.end()) h.similarity = it->second;
    for (const auto& q : queries) h.coverage = std::max(h.coverage, coverage(q.terms, h));
    h.weak = h.coverage < kFewWords && h.similarity < close;
    auto w = word_set(h.passage.text);
    if (std::any_of(words.begin(), words.end(), [&](const auto& other) { return same_text(w, other); })) continue;
    words.push_back(std::move(w));
    out.push_back(std::move(h));
  }
  return out;
}
