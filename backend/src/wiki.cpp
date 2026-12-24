#include "wiki.hpp"

#include <algorithm>
#include <array>
#include <set>

#include "content.hpp"
#include "fields.hpp"
#include "sha256.hpp"

using json = nlohmann::json;

namespace {

constexpr size_t kMaxRun = 20 * 1024 * 1024;
constexpr size_t kMaxPage = 500'000;
constexpr int64_t kMaxWikis = 100;
constexpr int64_t kMaxPages = 2000;

std::string folder_of(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? "" : path.substr(0, slash);
}

size_t characters(const std::string& s) {
  return static_cast<size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

json parsed(const std::string& s) {
  json j = json::parse(s, nullptr, false);
  return j.is_discarded() ? json(nullptr) : j;
}

std::string key_field(const json& body) {
  const std::string key = fields::text(body, "key", 200);
  if (key.empty()) fields::bad("key is missing");
  return key;
}

std::string page_title(const json& body) {
  const std::string title = fields::trimmed(fields::text(body, "title", 300));
  if (title.empty()) fields::bad("the page needs a title");
  for (unsigned char c : title)
    if (c < 0x20 || std::string("[]|#^").find(static_cast<char>(c)) != std::string::npos) fields::bad("this title could not be linked to");
  return title;
}

}  // namespace

Wiki::Wiki(NoteStore& store, PassageIndex& passages, Service& svc, Ask& ask, const std::string& db_path)
    : store_(store), passages_(passages), svc_(svc), ask_(ask) {
  db_ = fields::open_db(db_path, R"sql(
    CREATE TABLE IF NOT EXISTS wikis (
      id         INTEGER PRIMARY KEY AUTOINCREMENT,
      title      TEXT NOT NULL,
      folder     TEXT NOT NULL,
      scope      TEXT NOT NULL,                 -- as in ask.hpp
      state      TEXT NOT NULL DEFAULT 'null',  -- what is known from the sources so far
      run        TEXT NOT NULL DEFAULT 'null',  -- unfinished work and proposals
      rev        INTEGER NOT NULL DEFAULT 0,
      created_at INTEGER NOT NULL
    );
    CREATE TABLE IF NOT EXISTS pages (
      wiki_id  INTEGER NOT NULL,
      key      TEXT NOT NULL,
      note_uid TEXT NOT NULL,
      base     TEXT NOT NULL,  -- Markdown as it was when the user accepted it
      PRIMARY KEY (wiki_id, key)
    );
  )sql");
}

json Wiki::row(int64_t id) {
  Stmt s(*db_, "SELECT title, folder, scope, state, run, rev FROM wikis WHERE id = ?");
  s.bind(1, id);
  if (!s.step()) throw ServiceError(404, "wiki not found");
  return {{"id", id}, {"title", s.col_text(0)}, {"folder", s.col_text(1)}, {"scope", parsed(s.col_text(2))},
          {"state", parsed(s.col_text(3))}, {"run", parsed(s.col_text(4))}, {"rev", s.col_int(5)}};
}

json Wiki::list() {
  std::lock_guard lock(mu_);
  json out = json::array();
  Stmt s(*db_, "SELECT id, title, folder, run != 'null', (SELECT COUNT(*) FROM pages WHERE wiki_id = wikis.id) FROM wikis ORDER BY id");
  while (s.step())
    out.push_back({{"id", s.col_int(0)}, {"title", s.col_text(1)}, {"folder", s.col_text(2)}, {"unfinished", s.col_int(3) != 0}, {"pages", s.col_int(4)}});
  return out;
}

json Wiki::create(const json& body) {
  const std::string title = page_title(body), folder = Vault::clean_folder(fields::trimmed(fields::text(body, "folder", 1000)));
  if (folder.empty()) fields::bad("the wiki needs a folder of its own");
  const json scope = Ask::clean_scope(body.value("scope", json()));
  int64_t id = 0;
  {
    std::lock_guard lock(mu_);
    Stmt count(*db_, "SELECT COUNT(*), SUM(folder = ?) FROM wikis");
    count.bind(1, folder);
    if (count.step() && count.col_int(0) >= kMaxWikis) throw ServiceError(409, "too many wikis");
    if (count.col_int(1) > 0) throw ServiceError(409, "another wiki uses this folder already");
    Stmt(*db_, "INSERT INTO wikis(title, folder, scope, created_at) VALUES (?, ?, ?, ?)").bind(1, title).bind(2, folder).bind(3, scope.dump()).bind(4, now_ms()).run();
    id = db_->last_insert_id();
  }
  return get(id);
}

json Wiki::update(int64_t id, const json& body) {
  {
    std::lock_guard lock(mu_);
    const json now = row(id);
    const std::string title = body.contains("title") ? page_title(body) : now["title"].get<std::string>();
    const json scope = body.contains("scope") ? Ask::clean_scope(body["scope"]) : now["scope"];
    Stmt(*db_, "UPDATE wikis SET title = ?, scope = ? WHERE id = ?").bind(1, title).bind(2, scope.dump()).bind(3, id).run();
  }
  return get(id);
}

void Wiki::remove(int64_t id) {
  std::lock_guard lock(mu_);
  row(id);
  Tx tx(*db_);
  Stmt(*db_, "DELETE FROM pages WHERE wiki_id = ?").bind(1, id).run();
  Stmt(*db_, "DELETE FROM wikis WHERE id = ?").bind(1, id).run();
  tx.commit();
}

std::unordered_map<std::string, int64_t> Wiki::notes_by_uid() {
  std::unordered_map<std::string, int64_t> out;
  for (const auto& n : store_.list()) out[store_.uid(n.id)] = n.id;
  return out;
}

json Wiki::get(int64_t id) {
  json out;
  std::vector<std::array<std::string, 3>> pages;
  {
    std::lock_guard lock(mu_);
    out = row(id);
    Stmt s(*db_, "SELECT key, note_uid, base FROM pages WHERE wiki_id = ? ORDER BY rowid");
    s.bind(1, id);
    while (s.step()) pages.push_back({s.col_text(0), s.col_text(1), s.col_text(2)});
  }
  out["pages"] = json::array();
  if (pages.empty()) return out;
  const auto ids = notes_by_uid();
  for (const auto& [key, uid, base] : pages) {
    json p = {{"key", key}, {"base", base}, {"note_id", nullptr}};
    const auto it = ids.find(uid);
    if (const auto note = it == ids.end() ? std::nullopt : store_.get(it->second)) {
      p["note_id"] = note->id;
      p["title"] = note->title;
      p["updated_at"] = note->updated_at;
      p["markdown"] = svc_.note_markdown(note->id);
      p["edited"] = p["markdown"] != base;
    }
    out["pages"].push_back(std::move(p));
  }
  return out;
}

// ---- sources ---------------------------------------------------------------------------

std::vector<Wiki::Source> Wiki::resolve(int64_t id) {
  json scope;
  std::set<std::string> own;  // pages of any wiki: it must not feed on itself
  {
    std::lock_guard lock(mu_);
    scope = row(id)["scope"];
    Stmt s(*db_, "SELECT note_uid FROM pages");
    while (s.step()) own.insert(s.col_text(0));
  }
  const auto wanted = ask_.resolve(scope);
  const auto templates = svc_.template_folders();
  std::vector<Source> out;
  auto notes = store_.list();
  std::sort(notes.begin(), notes.end(), [](const NoteSummary& a, const NoteSummary& b) { return a.path != b.path ? a.path < b.path : a.id < b.id; });
  for (const auto& n : notes) {
    if (wanted && !wanted->notes.count(n.id)) continue;
    if (std::any_of(templates.begin(), templates.end(), [&](const std::string& f) { return n.path.rfind(f + "/", 0) == 0; })) continue;
    const std::string uid = store_.uid(n.id);
    if (uid.empty() || own.count(uid)) continue;
    out.push_back({"note:" + uid, n.title, folder_of(n.path), "ok", n.id, ""});
  }
  for (const auto& p : passages_.pdfs()) {
    if (wanted && !wanted->pdfs.count(p.name)) continue;
    out.push_back({"pdf:" + p.name, p.title, "", p.status, 0, p.name});
  }
  return out;
}

std::vector<Passage> Wiki::passages_of(const Source& s) {
  if (!s.note) return passages_.pdf_passages(s.pdf);
  const auto n = store_.get(s.note);
  return n ? split_note(parse_content(n->content)) : std::vector<Passage>{};
}

namespace {

std::pair<size_t, std::string> measure(const std::string& title, const std::vector<Passage>& passages) {
  Sha256 hash;
  auto add = [&](const std::string& s) { hash.update(s.data(), s.size()), hash.update("\n", 1); };
  size_t chars = 0;
  add(title);
  for (const auto& p : passages) add(p.heading), add(p.text), chars += characters(p.text);
  return {chars, hash.hex()};
}

}  // namespace

json Wiki::sources(int64_t id) {
  json out = json::array();
  std::unordered_map<int64_t, int64_t> version;
  for (const auto& n : store_.list()) version[n.id] = n.updated_at;
  for (const auto& s : resolve(id)) {
    Measure m;
    bool known = false;
    if (s.note) {
      std::lock_guard lock(measure_mu_);
      const auto it = measured_.find(s.note);
      if (it != measured_.end() && it->second.version == version[s.note]) m = it->second, known = true;
    }
    if (!known) {
      std::tie(m.chars, m.hash) = measure(s.title, passages_of(s));
      m.version = version[s.note];
      if (s.note) {
        std::lock_guard lock(measure_mu_);
        measured_[s.note] = m;
      }
    }
    if (s.note && m.chars == 0) continue;  // an empty note
    json j = {{"key", s.key}, {"kind", s.note ? "note" : "pdf"}, {"title", s.title}, {"folder", s.folder}, {"chars", m.chars}, {"hash", m.hash}, {"status", s.status}};
    if (s.note) j["note_id"] = s.note;
    else j["pdf"] = s.pdf;
    out.push_back(std::move(j));
  }
  return out;
}

json Wiki::source_text(int64_t id, const json& body) {
  const std::string key = key_field(body);
  for (const auto& s : resolve(id)) {
    if (s.key != key) continue;
    const auto passages = passages_of(s);
    json list = json::array();
    for (const auto& p : passages) {
      json j = {{"kind", s.note ? "note" : "pdf"}, {"title", s.title}, {"folder", s.folder}, {"heading", p.heading}, {"anchor", p.anchor}, {"text", p.text}};
      if (s.note) j["note_id"] = s.note;
      else j["pdf"] = s.pdf, j["page"] = p.page;
      list.push_back(std::move(j));
    }
    return {{"key", key}, {"title", s.title}, {"hash", measure(s.title, passages).second}, {"passages", list}};
  }
  throw ServiceError(404, "source not found");
}

// ---- work and pages ----------------------------------------------------------------------

json Wiki::save_run(int64_t id, const json& body) {
  const int64_t rev = fields::integer(body, "rev", -1);
  const json run = body.value("run", json());
  if (!run.is_null() && !run.is_object()) fields::bad("run must be an object");
  const std::string data = run.dump(-1, ' ', false, json::error_handler_t::replace);
  if (data.size() > kMaxRun) throw ServiceError(413, "this wiki has become too large");
  std::lock_guard lock(mu_);
  const json now = row(id);
  if (now["rev"] != rev) throw ServiceError(409, "this wiki is being worked on in another window");
  Tx tx(*db_);
  Stmt(*db_, "UPDATE wikis SET run = ?, rev = rev + 1 WHERE id = ?").bind(1, data).bind(2, id).run();
  if (body.contains("state")) {
    if (!body["state"].is_object()) fields::bad("state must be an object");
    const std::string state = body["state"].dump(-1, ' ', false, json::error_handler_t::replace);
    if (state.size() > kMaxRun) throw ServiceError(413, "this wiki has become too large");
    Stmt(*db_, "UPDATE wikis SET state = ? WHERE id = ?").bind(1, state).bind(2, id).run();
  }
  tx.commit();
  return {{"rev", rev + 1}};
}

json Wiki::apply(int64_t id, const json& body) {
  const std::string key = key_field(body), title = page_title(body), markdown = fields::text(body, "markdown", kMaxPage),
                    base = fields::text(body, "base", kMaxPage);  // see mergeEdits in frontend/src/wiki/page.ts
  const int64_t seen = fields::integer(body, "seen", 0);
  if (fields::blank(markdown)) fields::bad("the page is empty");
  std::lock_guard applying(apply_mu_);
  std::string folder, uid;
  {
    std::lock_guard lock(mu_);
    folder = row(id)["folder"];
    Stmt s(*db_, "SELECT note_uid FROM pages WHERE wiki_id = ? AND key = ?");
    s.bind(1, id).bind(2, key);
    if (s.step()) uid = s.col_text(0);
    Stmt count(*db_, "SELECT COUNT(*) FROM pages WHERE wiki_id = ?");
    count.bind(1, id);
    if (uid.empty() && count.step() && count.col_int(0) >= kMaxPages) throw ServiceError(409, "this wiki has too many pages");
  }
  const auto ids = uid.empty() ? std::unordered_map<std::string, int64_t>{} : notes_by_uid();
  const auto it = ids.find(uid);
  const auto note = uid.empty() || it == ids.end() ? std::nullopt : store_.get(it->second);
  int64_t note_id = 0;
  if (note) {
    // never over something the user has not seen
    if (note->updated_at != seen) throw ServiceError(409, "the page has changed meanwhile");
    // the title is the user's: they may have renamed the page
    svc_.update_note_markdown(note->id, note->title, markdown, SaveInfo{"ai", true, seen, nullptr});
    note_id = note->id;
  } else {
    if (seen != 0) throw ServiceError(409, "the page was deleted meanwhile");
    note_id = svc_.create_note_markdown(title, markdown, folder)["id"].get<int64_t>();
  }
  std::lock_guard lock(mu_);
  Stmt(*db_, "INSERT INTO pages(wiki_id, key, note_uid, base) VALUES (?, ?, ?, ?) "
             "ON CONFLICT(wiki_id, key) DO UPDATE SET note_uid = excluded.note_uid, base = excluded.base")
      .bind(1, id).bind(2, key).bind(3, store_.uid(note_id)).bind(4, base.empty() ? svc_.note_markdown(note_id) : base).run();
  return {{"note_id", note_id}};
}

json Wiki::drop_page(int64_t id, const json& body) {
  const std::string key = key_field(body);
  std::lock_guard applying(apply_mu_);
  std::string uid;
  {
    std::lock_guard lock(mu_);
    Stmt s(*db_, "SELECT note_uid FROM pages WHERE wiki_id = ? AND key = ?");
    s.bind(1, id).bind(2, key);
    if (!s.step()) throw ServiceError(404, "page not found");
    uid = s.col_text(0);
  }
  const auto ids = notes_by_uid();
  if (const auto it = ids.find(uid); it != ids.end()) {
    const auto note = store_.get(it->second);
    if (note && note->updated_at != fields::integer(body, "seen", 0)) throw ServiceError(409, "the page has changed meanwhile");
    svc_.delete_note(it->second);
  }
  std::lock_guard lock(mu_);
  Stmt(*db_, "DELETE FROM pages WHERE wiki_id = ? AND key = ?").bind(1, id).bind(2, key).run();
  return {{"ok", true}};
}

void Wiki::follow_uid(const std::string& from, const std::string& to) {
  std::lock_guard lock(mu_);
  Stmt(*db_, "UPDATE pages SET note_uid = ? WHERE note_uid = ?").bind(1, to).bind(2, from).run();
}

void Wiki::follow_folder(const std::string& from, const std::string& to) {
  std::lock_guard lock(mu_);
  std::vector<std::pair<int64_t, std::pair<std::string, std::string>>> moved;
  auto follow = [&](std::string f) { return f == from || f.rfind(from + "/", 0) == 0 ? to + f.substr(from.size()) : f; };
  {
    Stmt s(*db_, "SELECT id, folder, scope FROM wikis");
    while (s.step()) {
      json scope = parsed(s.col_text(2));
      if (scope.is_object() && scope.contains("folders") && scope["folders"].is_array())
        for (auto& f : scope["folders"])
          if (f.is_string()) f = follow(f.get<std::string>());
      moved.push_back({s.col_int(0), {follow(s.col_text(1)), scope.dump()}});
    }
  }
  for (const auto& [id, now] : moved) Stmt(*db_, "UPDATE wikis SET folder = ?, scope = ? WHERE id = ?").bind(1, now.first).bind(2, now.second).bind(3, id).run();
}
