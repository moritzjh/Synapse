#include "brain.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>

#include "content.hpp"
#include "fields.hpp"

using json = nlohmann::json;

namespace {

constexpr size_t kMaxCapture = 200'000;
constexpr size_t kMaxFolders = 5000;
constexpr std::array<const char*, 5> kHomes = {"inbox", "projects", "areas", "resources", "archive"};

bool is_category(const std::string& s) { return s != "inbox" && std::find(kHomes.begin(), kHomes.end(), s) != kHomes.end(); }

std::string parent_of(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? "" : path.substr(0, slash);
}
std::string name_of(const std::string& path) { return path.substr(path.rfind('/') + 1); }
bool inside(const std::string& path, const std::string& folder) { return path.rfind(folder + "/", 0) == 0; }

std::string default_home(const std::string& kind, const std::string& lang) {
  static const std::map<std::string, std::pair<const char*, const char*>> names = {
      {"inbox", {"Eingang", "Inbox"}}, {"projects", {"Projekte", "Projects"}}, {"areas", {"Bereiche", "Areas"}},
      {"resources", {"Ressourcen", "Resources"}}, {"archive", {"Archiv", "Archive"}}};
  const auto& n = names.at(kind);
  return lang == "de" ? n.first : n.second;
}

// Which home a folder of the top level is by its name: "1. Projects", "02 - Bereiche", "Archiv".
std::string home_by_name(const std::string& folder) {
  std::string s;
  for (char c : folder) s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  s.erase(0, std::min(s.size(), s.find_first_not_of("0123456789 .-_)")));
  static const std::map<std::string, const char*> known = {
      {"inbox", "inbox"}, {"eingang", "inbox"}, {"posteingang", "inbox"}, {"projects", "projects"}, {"projekte", "projects"},
      {"areas", "areas"}, {"bereiche", "areas"}, {"resources", "resources"}, {"ressourcen", "resources"},
      {"archive", "archive"}, {"archives", "archive"}, {"archiv", "archive"}};
  const auto it = known.find(s);
  return it == known.end() ? "" : it->second;
}

json text_node(const std::string& s) { return {{"type", "text"}, {"text", s}}; }

// One line of what was captured: web addresses become links, everything else stays as typed.
json line_nodes(const std::string& line) {
  json out = json::array();
  size_t done = 0;
  for (size_t at = line.find("http"); at != std::string::npos; at = line.find("http", at + 1)) {
    if (at < done || (line.compare(at, 7, "http://") != 0 && line.compare(at, 8, "https://") != 0)) continue;
    size_t end = std::min(line.size(), line.find_first_of(" \t<>\"", at));
    while (end > at && std::string(".,;:!?'").find(line[end - 1]) != std::string::npos) --end;
    // "(https://a.de)" but "https://de.wikipedia.org/wiki/Zelle_(Biologie)"
    if (end > at && line[end - 1] == ')' && line.substr(at, end - at).find('(') == std::string::npos) --end;
    if (end - at < 9) continue;
    if (at > done) out.push_back(text_node(line.substr(done, at - done)));
    json link = text_node(line.substr(at, end - at));
    link["marks"] = json::array({{{"type", "link"}, {"attrs", {{"href", line.substr(at, end - at)}}}}});
    out.push_back(std::move(link));
    done = end;
  }
  if (done < line.size()) out.push_back(text_node(line.substr(done)));
  return out;
}

std::vector<std::string> lines_of(const std::string& text) {
  std::vector<std::string> out(1);
  for (char c : text) {
    if (c == '\n') out.emplace_back();
    else if (c != '\r') out.back() += c;
  }
  return out;
}

bool is_address(const std::string& s) {
  return (s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0) && s.find_first_of(" \t") == std::string::npos;
}

// "https://www.example.com/a" → "example.com"
std::string host_of(const std::string& url) {
  std::string h = url.substr(url.find("://") + 3);
  h = h.substr(0, h.find_first_of("/?#"));
  if (const size_t at = h.rfind('@'); at != std::string::npos) h = h.substr(at + 1);
  return h.rfind("www.", 0) == 0 ? h.substr(4) : h;
}

json object_of(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_object() ? *it : json::object();
}

std::string string_of(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}

bool flag(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_boolean() && it->get<bool>();
}

}  // namespace

Brain::Brain(NoteStore& store, Vault& vault, Service& svc, const std::string& db_path) : store_(store), vault_(vault), svc_(svc) {
  db_ = fields::open_db(db_path, "CREATE TABLE IF NOT EXISTS options (id INTEGER PRIMARY KEY CHECK (id = 1), data TEXT NOT NULL);");
}

json Brain::load() {
  Stmt s(*db_, "SELECT data FROM options WHERE id = 1");
  json data = s.step() ? json::parse(s.col_text(0), nullptr, false) : json::object();
  return data.is_object() ? data : json::object();
}

void Brain::save(const json& data) {
  Stmt(*db_, "INSERT INTO options(id, data) VALUES (1, ?) ON CONFLICT(id) DO UPDATE SET data = excluded.data").bind(1, data.dump()).run();
}

json Brain::snapshot() {
  std::lock_guard lock(mu_);
  return load();
}

json Brain::detected(const std::string& lang) {
  json homes = json::object();
  for (const auto& f : vault_.folders())
    if (f.find('/') == std::string::npos)
      if (const std::string kind = home_by_name(f); !kind.empty() && !homes.contains(kind)) homes[kind] = f;
  for (const char* kind : kHomes)
    if (!homes.contains(kind)) homes[kind] = default_home(kind, lang);
  return homes;
}

std::map<std::string, std::string> Brain::categories(const json& data) {
  std::map<std::string, std::string> home, out;  // home: folder → kind
  const json homes = object_of(data, "homes"), own = object_of(data, "folders");
  for (const char* kind : kHomes) home[string_of(homes, kind)] = kind;
  std::set<std::string> pages;  // "A/B.md" with subpages in "A/B/" is one page, not a folder
  for (const auto& n : store_.list())
    if (n.path.size() > 3) pages.insert(n.path.substr(0, n.path.size() - 3));
  for (const auto& f : vault_.folders()) {
    if (home.count(f) || pages.count(f)) continue;
    if (const std::string given = string_of(own, f.c_str()); is_category(given)) {
      out[f] = given;
      continue;
    }
    const auto parent = home.find(parent_of(f));
    if (parent != home.end() && !parent->first.empty() && parent->second != "inbox") out[f] = parent->second;
  }
  return out;
}

int64_t Brain::changes() {
  std::lock_guard lock(mu_);
  return db_->changes();
}

json Brain::overview() {
  const json data = snapshot();
  json out = {{"on", flag(data, "on")}, {"wiki", flag(data, "wiki")}};
  if (!flag(data, "on")) return out;
  const json homes = object_of(data, "homes"), projects = object_of(data, "projects"), archived = object_of(data, "archived");
  out["homes"] = homes;
  out["folders"] = object_of(data, "folders");
  out["inbox"] = json::array();
  out["loose"] = json::object();  // notes that lie directly in a home folder
  for (const char* kind : kHomes)
    if (is_category(kind)) out[kind] = json::array(), out["loose"][kind] = 0;

  const auto cats = categories(data);
  std::map<std::string, std::pair<int, int64_t>> count;  // notes in a folder, last change
  const std::string inbox = string_of(homes, "inbox");
  const auto notes = store_.list();
  std::set<std::string> pages;
  for (const auto& n : notes)
    if (n.path.size() > 3) pages.insert(n.path.substr(0, n.path.size() - 3));
  for (const auto& n : notes) {
    const std::string folder = parent_of(n.path);
    // a subpage moves along with its page
    if (folder == inbox || (inside(folder, inbox) && !pages.count(folder)))
      out["inbox"].push_back({{"id", n.id}, {"title", n.title}, {"path", n.path}, {"created_at", n.created_at}, {"updated_at", n.updated_at}});
    for (const char* kind : kHomes)
      if (is_category(kind) && !folder.empty() && folder == string_of(homes, kind)) out["loose"][kind] = out["loose"][kind].get<int>() + 1;
    for (std::string f = folder; !f.empty(); f = parent_of(f))
      if (cats.count(f)) {
        auto& c = count[f];
        c.first++;
        c.second = std::max(c.second, n.updated_at);
      }
  }
  // what came first is sorted first
  std::sort(out["inbox"].begin(), out["inbox"].end(), [](const json& a, const json& b) {
    return std::make_pair(a["created_at"].get<int64_t>(), a["id"].get<int64_t>()) < std::make_pair(b["created_at"].get<int64_t>(), b["id"].get<int64_t>());
  });
  for (const auto& [path, kind] : cats) {
    json item = {{"path", path}, {"name", name_of(path)}, {"notes", count[path].first}, {"updated_at", count[path].second}};
    const json meta = object_of(kind == "archive" ? archived : projects, path.c_str());
    if (kind == "projects" || kind == "archive") {
      item["goal"] = string_of(meta, "goal");
      item["due"] = string_of(meta, "due");
    }
    if (kind == "archive") {
      item["from"] = string_of(meta, "from");
      item["kind"] = string_of(meta, "kind");
      item["at"] = meta.contains("at") && meta["at"].is_number_integer() ? meta["at"] : json(0);
    }
    out[kind].push_back(std::move(item));
  }
  return out;
}

json Brain::set_options(const json& body) {
  for (const char* key : {"on", "wiki"})
    if (body.contains(key) && !body[key].is_boolean()) fields::bad(std::string(key) + " must be true or false");
  const std::string lang = fields::text(body, "lang", 10);
  const json found = detected(lang);
  {
    std::lock_guard lock(mu_);
    json data = load();
    for (const char* key : {"on", "wiki"})
      if (body.contains(key)) data[key] = body[key];
    if (!data.contains("homes") || !data["homes"].is_object()) data["homes"] = found;
    if (body.contains("homes")) {
      if (!body["homes"].is_object()) fields::bad("homes must be an object");
      for (const char* kind : kHomes) {
        if (!body["homes"].contains(kind)) continue;
        const std::string folder = fields::text(body["homes"], kind, 1000);
        const std::string clean = fields::blank(folder) ? default_home(kind, lang) : Vault::clean_folder(fields::trimmed(folder));
        if (clean.empty()) fields::bad("this folder name is not possible");
        data["homes"][kind] = clean;
      }
      std::set<std::string> different;
      for (const char* kind : kHomes) different.insert(string_of(data["homes"], kind));
      if (different.size() != kHomes.size()) fields::bad("each of the five needs its own folder");
      const std::string inbox = string_of(data["homes"], "inbox");
      for (const auto& f : different)
        if (inside(f, inbox)) fields::bad("the inbox cannot contain the other folders");
    }
    if (body.contains("folders")) {
      if (!body["folders"].is_object() || body["folders"].size() > kMaxFolders) fields::bad("folders must be an object");
      json folders = json::object();
      for (const auto& [path, kind] : body["folders"].items()) {
        const std::string clean = Vault::clean_folder(path);
        if (!kind.is_string() || !is_category(kind.get<std::string>()) || clean.empty() || path.size() > 1000) fields::bad("unknown category or folder");
        folders[clean] = kind;
      }
      data["folders"] = std::move(folders);
    }
    save(data);
  }
  return overview();
}

json Brain::capture(const json& body, const std::string& uid) {
  const std::string text = fields::trimmed(fields::text(body, "text", kMaxCapture));
  std::string title = fields::trimmed(fields::text(body, "title", 1000));
  if (text.empty() && title.empty()) fields::bad("there is nothing to keep");
  const json data = snapshot();
  const bool on = flag(data, "on");
  if (!on && uid.empty()) throw ServiceError(409, "the inbox is turned off");

  auto lines = lines_of(text);
  if (title.empty()) {
    // the first line is the title, if it is one
    const std::string first = fields::trimmed(lines[0]);
    if (is_address(first)) title = host_of(first);
    else if (first.size() <= 120 && first.find("://") == std::string::npos) {
      title = first;
      lines.erase(lines.begin());
    } else {
      title = fields::shortened(first, 80);
      if (const size_t space = title.rfind(' '); title.size() < first.size() && space != std::string::npos && space > 30) title.resize(space);
      title += " …";
    }
  }
  std::replace_if(title.begin(), title.end(), [](unsigned char c) { return c < 0x20; }, ' ');
  json blocks = json::array();
  for (const auto& line : lines) {
    json nodes = line_nodes(line);
    if (nodes.empty() && blocks.empty()) continue;
    json p = {{"type", "paragraph"}};
    if (!nodes.empty()) p["content"] = std::move(nodes);
    blocks.push_back(std::move(p));
  }
  if (blocks.empty()) blocks.push_back({{"type", "paragraph"}});
  const json note = svc_.create_note(title, json{{"type", "doc"}, {"content", blocks}}.dump(), on ? string_of(object_of(data, "homes"), "inbox") : "", uid);
  return {{"id", note["id"]}, {"title", note["title"]}};
}

json Brain::suggest(int64_t note_id) {
  const json data = snapshot();
  json out = json::array();
  if (!flag(data, "on")) return out;
  const auto note = store_.get(note_id);
  if (!note) throw ServiceError(404, "note not found");
  json near = svc_.similar(note_id, 20);
  // just written, or not close enough to anything for a link
  if (near.empty())
    for (const auto& n : svc_.semantic_search(fields::shortened(note->title + "\n" + plain_text(parse_content(note->content)), 2000), 20))
      if (n["score"].get<double>() >= 0.5) near.push_back(n);  // below that, notes share little more than their language

  const auto cats = categories(data);
  std::map<int64_t, std::string> paths;
  for (const auto& n : store_.list()) paths[n.id] = n.path;
  struct Score {
    double best = 0, sum = 0;
    std::string because;
  };
  std::map<std::string, Score> scores;
  for (const auto& n : near) {
    if (n["id"] == note_id) continue;
    std::string f = parent_of(paths[n["id"].get<int64_t>()]);
    while (!f.empty() && !cats.count(f)) f = parent_of(f);
    if (f.empty() || cats.at(f) == "archive") continue;
    Score& s = scores[f];
    const double score = n["score"].get<double>();
    if (score > s.best) s.best = score, s.because = n["title"].get<std::string>();
    s.sum += score;
  }
  std::vector<std::pair<std::string, Score>> order(scores.begin(), scores.end());
  // the closest note decides, several close ones break the tie
  auto value = [](const Score& s) { return s.best + 0.1 * std::min(3.0, s.sum - s.best); };
  std::stable_sort(order.begin(), order.end(), [&](const auto& a, const auto& b) { return value(a.second) > value(b.second); });
  for (const auto& [path, s] : order) {
    if (out.size() == 3) break;
    out.push_back({{"path", path}, {"category", cats.at(path)}, {"because", s.because}});
  }
  return out;
}

json Brain::create_project(const json& body) {
  const std::string name = Vault::clean_folder(fields::trimmed(fields::text(body, "name", 300)));
  if (name.empty() || name.find('/') != std::string::npos) fields::bad("please give the project a name without a slash");
  const json meta = {{"goal", fields::text(body, "goal", 2000)}, {"due", fields::day(body, "due")}};
  std::lock_guard moving(move_mu_);
  const std::string path = string_of(object_of(snapshot(), "homes"), "projects") + "/" + name;
  if (path[0] == '/') throw ServiceError(409, "the second brain mode is turned off");
  const auto all = vault_.folders();
  if (std::find(all.begin(), all.end(), path) != all.end()) throw ServiceError(409, "there is a folder with this name already");
  svc_.create_folder(path);
  std::lock_guard lock(mu_);
  json data = load();
  data["projects"][path] = meta;
  save(data);
  return {{"path", path}};
}

json Brain::update_project(const json& body) {
  const std::string path = Vault::clean_folder(fields::text(body, "path", 1000));
  const json meta = {{"goal", fields::text(body, "goal", 2000)}, {"due", fields::day(body, "due")}};
  const auto cats = categories(snapshot());
  if (const auto it = cats.find(path); it == cats.end() || it->second != "projects") throw ServiceError(404, "project not found");
  std::lock_guard lock(mu_);
  json data = load();
  data["projects"][path] = meta;
  save(data);
  return {{"path", path}};
}

json Brain::archive(const json& body) {
  const std::string path = Vault::clean_folder(fields::text(body, "path", 1000));
  std::lock_guard moving(move_mu_);
  const json before = snapshot();
  const auto cats = categories(before);
  const auto it = cats.find(path);
  if (it == cats.end() || it->second == "archive") throw ServiceError(404, "folder not found");
  const std::string home = string_of(object_of(before, "homes"), "archive");
  if (home == path || inside(home, path)) throw ServiceError(409, "the archive is inside this folder");
  const auto all = vault_.folders();
  std::string to = home + "/" + name_of(path);
  for (int n = 2; std::find(all.begin(), all.end(), to) != all.end(); ++n) to = home + "/" + name_of(path) + " " + std::to_string(n);

  json meta = object_of(object_of(before, "projects"), path.c_str());
  meta["from"] = path;
  meta["kind"] = it->second;
  meta["own"] = object_of(before, "folders").contains(path);  // had its category by itself, not from its home
  meta["at"] = now_ms();
  svc_.rename_folder(path, to);
  std::lock_guard lock(mu_);
  json data = load();
  // follow_folder() has moved these along
  if (data.contains("projects")) data["projects"].erase(to);
  if (data.contains("folders")) data["folders"].erase(to);
  data["archived"][to] = meta;
  save(data);
  return {{"path", to}};
}

json Brain::reopen(const json& body) {
  const std::string path = Vault::clean_folder(fields::text(body, "path", 1000));
  std::lock_guard moving(move_mu_);
  const json before = snapshot();
  const auto cats = categories(before);
  if (const auto it = cats.find(path); it == cats.end() || it->second != "archive") throw ServiceError(404, "folder not found");
  const json meta = object_of(object_of(before, "archived"), path.c_str());
  const std::string kind = is_category(string_of(meta, "kind")) && string_of(meta, "kind") != "archive" ? string_of(meta, "kind") : "projects";
  // back to where it was, or next to the others if that place is gone
  std::string to = Vault::clean_folder(string_of(meta, "from"));
  const auto all = vault_.folders();
  auto taken = [&](const std::string& f) { return std::find(all.begin(), all.end(), f) != all.end(); };
  if (to.empty() || inside(to, path)) to = string_of(object_of(before, "homes"), kind.c_str()) + "/" + name_of(path);
  const std::string wanted = to;
  for (int n = 2; taken(to); ++n) to = wanted + " " + std::to_string(n);
  svc_.rename_folder(path, to);
  std::lock_guard lock(mu_);
  json data = load();
  if (data.contains("archived")) data["archived"].erase(to);
  if (kind == "projects") data["projects"][to] = {{"goal", string_of(meta, "goal")}, {"due", string_of(meta, "due")}};
  if (flag(meta, "own") || parent_of(to) != string_of(object_of(data, "homes"), kind.c_str())) data["folders"][to] = kind;
  else if (data.contains("folders")) data["folders"].erase(to);
  save(data);
  return {{"path", to}};
}

void Brain::follow_folder(const std::string& from, const std::string& to) {
  std::lock_guard lock(mu_);
  json data = load();
  auto moved = [&](const std::string& path) { return path == from ? to : inside(path, from) ? to + path.substr(from.size()) : path; };
  const json old = data;
  if (data.contains("homes") && data["homes"].is_object())
    for (auto& folder : data["homes"])
      if (folder.is_string()) folder = moved(folder.get<std::string>());
  for (const char* key : {"folders", "projects", "archived"}) {
    const json entries = object_of(old, key);  // must outlive the loop
    json next = json::object();
    for (const auto& [path, value] : entries.items()) next[moved(path)] = value;
    data[key] = std::move(next);
  }
  if (data != old) save(data);
}
