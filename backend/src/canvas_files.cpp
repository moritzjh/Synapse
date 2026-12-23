#include "canvas_files.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>

#include "passages.hpp"
#include "service.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include "vault.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;
using ordered = nlohmann::ordered_json;  // keeps the order of the fields, so files change as little as possible

namespace {

constexpr size_t kMaxBytes = 10 * 1024 * 1024;
constexpr size_t kMaxFiles = 5000;
constexpr int kMaxDepth = 60;
const std::string kExt = ".canvas";
const std::string kTrash = ".trash/";

std::string rel_str(const fs::path& p) {
  const auto u = p.generic_u8string();
  return std::string(u.begin(), u.end());
}

std::string name_of(const std::string& path) { return path.substr(path.rfind('/') + 1); }
std::string folder_of(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? "" : path.substr(0, slash);
}
std::string title_of(const std::string& path) {
  const std::string name = name_of(path);
  return name.substr(0, name.size() - std::min(name.size(), kExt.size()));
}
bool ends_with(const std::string& s, const std::string& end) { return s.size() > end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0; }

int64_t changed_at(const fs::path& p) {
  using std::chrono::duration_cast, std::chrono::microseconds;
  // Between the clock of the file system and unix time. Measured once: the same file must give the same
  // time whenever it is asked for, the browser compares them.
  static const int64_t offset = now_ms() * 1000 - duration_cast<microseconds>(fs::file_time_type::clock::now().time_since_epoch()).count();
  std::error_code ec;
  const auto written = fs::last_write_time(p, ec);
  return ec ? 0 : (duration_cast<microseconds>(written.time_since_epoch()).count() + offset) / 1000;
}

std::string read_file(const fs::path& p) {
  std::error_code ec;
  if (const auto size = fs::file_size(p, ec); ec || size > kMaxBytes) throw ServiceError(413, "canvas too large");
  std::ifstream in(p, std::ios::binary);
  if (!in) throw ServiceError(404, "canvas not found");
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// First to a second file, so that a full disk or a crash cannot leave half a canvas behind.
void write_file(const fs::path& p, const std::string& text) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  fs::path tmp = p;
  tmp += ".synapse-tmp";
  bool ok;
  {
    std::ofstream out(tmp, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    ok = out.good();
  }
  if (ok) fs::rename(tmp, p, ec);
  if (!ok || ec) {
    std::error_code ignored;
    fs::remove(tmp, ignored);
    throw ServiceError(500, "the canvas could not be saved");
  }
}

bool too_deep(const std::string& text) {
  int depth = 0;
  bool in_string = false;
  for (size_t i = 0; i < text.size(); i++) {
    const char c = text[i];
    if (in_string) {
      if (c == '\\') i++;
      else if (c == '"') in_string = false;
    } else if (c == '"') in_string = true;
    else if (c == '[' || c == '{') {
      if (++depth > kMaxDepth) return true;
    } else if (c == ']' || c == '}') depth--;
  }
  return false;
}

// discarded if it is not a canvas. An empty file is an empty canvas, Obsidian creates such files.
ordered parse(const std::string& text) {
  const ordered bad(ordered::value_t::discarded);
  if (text.find_first_not_of(" \t\r\n") == std::string::npos) return ordered::object();
  if (text.size() > kMaxBytes || too_deep(text)) return bad;
  ordered j = ordered::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return bad;
  for (const char* k : {"nodes", "edges"})
    if (j.contains(k) && !j[k].is_array()) return bad;
  return j;
}

// Laid out like Obsidian does it: one card or arrow per line, easy on version control and sync.
std::string format(const ordered& j) {
  std::string out = "{";
  bool first = true;
  for (const auto& [key, value] : j.items()) {
    out += (first ? "\n\t" : ",\n\t") + ordered(key).dump() + ":";
    first = false;
    if ((key == "nodes" || key == "edges") && !value.empty()) {
      out += "[";
      for (size_t i = 0; i < value.size(); i++) out += (i ? ",\n\t\t" : "\n\t\t") + value[i].dump();
      out += "\n\t]";
    } else {
      out += value.dump();
    }
  }
  return out + (first ? "}" : "\n}");
}

std::string text_field(const ordered& o, const char* key) {
  if (!o.is_object()) return "";
  const auto it = o.find(key);
  return it != o.end() && it->is_string() ? it->get<std::string>() : "";
}

size_t card_count(const ordered& j) { return j.is_object() && j.contains("nodes") ? j["nodes"].size() : 0; }

// Everything on a canvas that can be read, one piece per line.
std::string words_of(const ordered& j) {
  std::string out;
  for (const char* list : {"nodes", "edges"}) {
    if (!j.is_object() || !j.contains(list)) continue;
    for (const auto& e : j[list])
      for (const char* key : {"text", "label", "url"})
        if (const std::string s = text_field(e, key); !s.empty()) out += s + '\n';
  }
  return out;
}

// Some text around the first hit, the hit in <b>. Offsets are only right if folding kept the length.
std::string snippet(const std::string& text, const std::string& folded, const std::string& word) {
  size_t at = folded.find(word);
  if (at == std::string::npos) return "";
  if (folded.size() != text.size()) at = std::min(at, text.size());
  const auto inside = [&](size_t i) { return i > 0 && i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80; };
  size_t from = at > 40 ? at - 40 : 0, mid = std::min(at + word.size(), text.size()), to = std::min(mid + 80, text.size());
  while (inside(from)) from--;
  while (inside(at)) at--;
  while (inside(mid)) mid++;
  while (inside(to)) to++;
  std::string out = (from ? "…" : "") + text.substr(from, at - from) + "<b>" + text.substr(at, mid - at) + "</b>" + text.substr(mid, to - mid) + (to < text.size() ? "…" : "");
  std::replace(out.begin(), out.end(), '\n', ' ');
  return out;
}

bool hidden_or_ours(const std::string& name) { return name.empty() || name[0] == '.' || name == "attachments" || name == "node_modules"; }

// A path below the vault that means what it says: no "..", no hidden folders, nothing Windows reads differently.
bool plain_path(const std::string& path) {
  if (path.empty() || path.size() > 2000 || path.find_first_of(std::string("\\:\0", 3)) != std::string::npos) return false;
  std::stringstream ss(path);
  size_t length = 0;
  for (std::string part; std::getline(ss, part, '/');) {
    if (part.empty() || part[0] == '.') return false;
    length += part.size() + 1;
  }
  return length == path.size() + 1;  // no "/" at the end
}

// Nothing on the way is a link that leads out of `root`.
bool stays_inside(const fs::path& root, const fs::path& file) {
  std::error_code e1, e2;
  const fs::path base = fs::canonical(root, e1), full = fs::canonical(file, e2);
  if (e1 || e2) return false;
  return std::mismatch(base.begin(), base.end(), full.begin(), full.end()).first == base.end();
}

}  // namespace

std::vector<CanvasFiles::File> CanvasFiles::scan(const fs::path& dir, bool trash) {
  std::vector<File> out;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && out.size() < kMaxFiles; it.increment(ec)) {
    std::error_code e2;
    const std::string name = rel_str(it->path().filename());
    if (it->is_symlink(e2)) {
      it.disable_recursion_pending();
      continue;  // could point at any file on the computer
    }
    if (it->is_directory(e2)) {
      if (!trash && hidden_or_ours(name)) it.disable_recursion_pending();
      continue;
    }
    if (!ends_with(name, kExt) || name[0] == '.' || !it->is_regular_file(e2)) continue;
    out.push_back({rel_str(it->path().lexically_relative(root_)), changed_at(it->path())});
  }
  return out;
}

json CanvasFiles::info(const std::string& path) {
  return {{"path", path}, {"title", title_of(path)}, {"updated_at", changed_at(root_ / paths::from(path))}};
}

fs::path CanvasFiles::existing(const std::string& path) {
  const fs::path file = root_ / paths::from(path);
  std::error_code ec;
  if (!plain_path(path) || !ends_with(path, kExt) || !fs::is_regular_file(file, ec) || !stays_inside(root_, file)) throw ServiceError(404, "canvas not found");
  return file;
}

std::string CanvasFiles::free_path(const std::string& folder, const std::string& title) {
  std::string name = title;
  std::replace(name.begin(), name.end(), '/', '-');
  name = title.find_first_not_of(" .") == std::string::npos ? "" : Vault::clean_folder(name);
  name = name.empty() ? "Canvas" : Vault::no_device(name);
  const std::string clean = Vault::clean_folder(folder), base = (clean.empty() ? "" : clean + "/") + name;
  std::string path = base + kExt;
  std::error_code ec;
  for (int n = 2; fs::exists(root_ / paths::from(path), ec); ++n) path = base + " " + std::to_string(n) + kExt;
  return path;
}

json CanvasFiles::list() {
  std::lock_guard lock(mu_);
  json out = json::array();
  for (const auto& f : scan(root_, false)) out.push_back({{"path", f.path}, {"title", title_of(f.path)}, {"updated_at", f.at}});
  return out;
}

json CanvasFiles::read(const std::string& path) {
  std::lock_guard lock(mu_);
  const std::string text = read_file(existing(path));
  json out = info(path);
  out["readable"] = !parse(text).is_discarded();
  out["text"] = text;
  out["hash"] = Sha256::of(text);
  return out;
}

json CanvasFiles::create(const std::string& folder, const std::string& title, const std::string& text) {
  const ordered j = parse(text);
  if (j.is_discarded()) throw ServiceError(400, "not a canvas");
  std::lock_guard lock(mu_);
  const std::string path = free_path(folder, title), out = format(j);
  write_file(root_ / paths::from(path), out);
  json r = info(path);
  r["hash"] = Sha256::of(out);
  return r;
}

json CanvasFiles::write(const std::string& path, const std::string& text, const std::string& base, bool copy) {
  const ordered j = parse(text);
  if (j.is_discarded()) throw ServiceError(400, "not a canvas");
  std::lock_guard lock(mu_);
  const fs::path file = existing(path);
  const std::string now = read_file(file), next = format(j);
  if (Sha256::of(now) != base && now != next) {
    if (!copy) throw ServiceError(409, "the canvas was changed elsewhere");
    write_file(root_ / paths::from(free_path(folder_of(path), title_of(path) + " (conflict)")), now);
  }
  if (now != next) {
    before_loss(path, now, next);
    write_file(file, next);
  }
  json r = info(path);
  r["hash"] = Sha256::of(next);
  return r;
}

// There are no earlier versions of a canvas, but when more than half of it goes, bit by bit or at once,
// the full one is put into the trash, where it can be brought back.
void CanvasFiles::before_loss(const std::string& path, const std::string& before, const std::string& after) {
  Session& s = sessions_[path];
  const size_t had = card_count(parse(before)), has = card_count(parse(after));
  if (had >= s.cards) s = {before, had, false};
  if (s.kept || s.cards < 4 || has * 2 > s.cards) return;
  write_file(to_trash(path), s.text);
  s.kept = true;
}

json CanvasFiles::move(const std::string& path, const std::string& folder, const std::string& title) {
  std::lock_guard lock(mu_);
  const fs::path file = existing(path);
  std::string to = free_path(folder, title);
  // only upper and lower case differ: on Windows and macOS the new name "exists" already
  const std::string wanted = (folder_of(to).empty() ? "" : folder_of(to) + "/") + Vault::no_device(Vault::clean_folder(title)) + kExt;
  std::error_code ec;
  if (wanted == path) return info(path);
  if (fs::equivalent(file, root_ / paths::from(wanted), ec)) to = wanted;
  const fs::path target = root_ / paths::from(to);
  fs::create_directories(target.parent_path(), ec);
  fs::rename(file, target, ec);
  if (ec) throw ServiceError(500, "the canvas could not be moved");
  if (auto s = sessions_.extract(path)) {
    s.key() = to;
    sessions_.erase(to);
    sessions_.insert(std::move(s));
  }
  return info(to);
}

fs::path CanvasFiles::to_trash(const std::string& path) {
  const fs::path dir = root_ / ".trash" / paths::from(folder_of(path));
  std::error_code ec;
  fs::create_directories(dir, ec);
  fs::path to = dir / paths::from(name_of(path));
  for (int n = 2; fs::exists(to, ec); ++n) to = dir / paths::from(title_of(path) + " " + std::to_string(n) + kExt);
  return to;
}

void CanvasFiles::remove(const std::string& path) {
  std::lock_guard lock(mu_);
  const fs::path file = existing(path), to = to_trash(path);
  std::error_code ec;
  fs::rename(file, to, ec);
  if (ec) throw ServiceError(500, "cannot move the canvas to .trash");
  fs::last_write_time(to, fs::file_time_type::clock::now(), ec);  // the trash shows when it was deleted
  sessions_.erase(path);
}

json CanvasFiles::search(const std::string& query) {
  std::vector<std::string> words;
  std::stringstream ss(fold_case(query.substr(0, 500)));
  for (std::string w; ss >> w;) words.push_back(w);
  json out = json::array();
  if (words.empty()) return out;
  std::lock_guard lock(mu_);
  for (const auto& f : scan(root_, false)) {
    try {
      const std::string text = words_of(parse(read_file(root_ / paths::from(f.path)))), folded = fold_case(text), title = fold_case(title_of(f.path));
      if (!std::all_of(words.begin(), words.end(), [&](const auto& w) { return folded.find(w) != std::string::npos || title.find(w) != std::string::npos; })) continue;
      out.push_back({{"path", f.path}, {"title", title_of(f.path)}, {"snippet", snippet(text, folded, words[0])}});
      if (out.size() >= 20) break;
    } catch (const std::exception&) {
      continue;  // one odd file must not hide the others
    }
  }
  return out;
}

void CanvasFiles::follow(const std::string& from, const std::string& to) noexcept {
  try {
    std::lock_guard lock(mu_);
    const std::string below = from + "/";
    auto moved = [&](ordered& node, const char* key) {
      const std::string file = text_field(node, key);
      if (file == from) node[key] = to;
      else if (file.rfind(below, 0) == 0) node[key] = to + "/" + file.substr(below.size());
      else return false;
      return true;
    };
    for (const auto& f : scan(root_, false)) {
      try {
        const fs::path file = root_ / paths::from(f.path);
        ordered j = parse(read_file(file));
        if (j.is_discarded() || !j.contains("nodes")) continue;
        bool changed = false;
        for (auto& node : j["nodes"]) {
          if (moved(node, "file")) changed = true;
          if (moved(node, "background")) changed = true;
        }
        if (changed) write_file(file, format(j));
      } catch (const std::exception& e) {
        std::cerr << "a canvas could not follow a renamed note: " << e.what() << "\n";
      }
    }
  } catch (const std::exception& e) {
    std::cerr << "canvases could not follow a renamed note: " << e.what() << "\n";
  }
}

// ---- device sync ----

ordered CanvasFiles::parsed(const std::string& text) { return parse(text); }
std::string CanvasFiles::formatted(const ordered& canvas) { return format(canvas); }

std::optional<std::map<std::string, std::string>> CanvasFiles::all() {
  std::lock_guard lock(mu_);
  std::error_code ec;
  if (!fs::is_directory(root_, ec)) return std::nullopt;
  const auto files = scan(root_, false);
  if (files.size() >= kMaxFiles) return std::nullopt;  // there may be more
  std::map<std::string, std::string> out;
  std::map<std::string, Known> known;
  for (const auto& f : files) {
    const fs::path p = root_ / paths::from(f.path);
    std::error_code e1, e2;
    const auto at = fs::last_write_time(p, e1);
    const auto size = fs::file_size(p, e2);
    if (e1 || e2) continue;
    Known k{at, size, ""};
    if (const auto it = hashes_.find(f.path); it != hashes_.end() && it->second.at == at && it->second.size == size) {
      k.hash = it->second.hash;
    } else {
      try {
        k.hash = Sha256::of(read_file(p));
      } catch (const ServiceError&) {
        continue;
      }
    }
    out[f.path] = k.hash;
    known[f.path] = std::move(k);
  }
  hashes_ = std::move(known);
  return out;
}

bool CanvasFiles::missing(const std::string& path) {
  std::error_code ec;
  if (!fs::is_directory(root_, ec)) return false;
  return fs::symlink_status(root_ / paths::from(path), ec).type() == fs::file_type::not_found;
}

std::optional<std::string> CanvasFiles::text(const std::string& path) {
  std::lock_guard lock(mu_);
  if (missing(path)) return std::nullopt;
  return read_file(existing(path));
}

bool CanvasFiles::replace(const std::string& path, const std::optional<std::string>& before, const std::optional<std::string>& after) {
  std::lock_guard lock(mu_);
  const fs::path file = root_ / paths::from(path);
  if (!plain_path(path) || !ends_with(path, kExt)) throw ServiceError(400, "invalid path");
  if (!before) {
    if (!missing(path)) return false;
    if (!after) return true;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (!stays_inside(root_, file.parent_path())) throw ServiceError(400, "invalid path");  // a link to somewhere else
    write_file(file, *after);
    return true;
  }
  if (missing(path) || read_file(existing(path)) != *before) return false;
  if (after) {
    before_loss(path, *before, *after);
    write_file(file, *after);
    return true;
  }
  const fs::path to = to_trash(path);
  std::error_code ec;
  fs::rename(file, to, ec);
  if (ec) throw ServiceError(500, "cannot move the canvas to .trash");
  fs::last_write_time(to, fs::file_time_type::clock::now(), ec);
  sessions_.erase(path);
  return true;
}

std::string CanvasFiles::add_beside(const std::string& path, const std::string& name, const std::string& text) {
  std::lock_guard lock(mu_);
  std::string title = Vault::clean_folder(title_of(path) + " (" + name + ")");
  std::replace(title.begin(), title.end(), '/', '-');
  const std::string base = (folder_of(path).empty() ? "" : folder_of(path) + "/") + title;
  for (int n = 1; n < 1000; ++n) {
    const std::string to = base + (n > 1 ? " " + std::to_string(n) : "") + kExt;
    const fs::path file = root_ / paths::from(to);
    std::error_code ec;
    if (fs::exists(file, ec)) {
      if (fs::is_regular_file(file, ec) && fs::file_size(file, ec) == text.size() && read_file(file) == text) return to;  // already there
      continue;
    }
    write_file(file, text);
    return to;
  }
  throw ServiceError(500, "too many versions of this canvas");
}

bool CanvasFiles::is_trash_key(const std::string& key) { return key.rfind(kTrash, 0) == 0 && ends_with(key, kExt); }

json CanvasFiles::trash() {
  std::lock_guard lock(mu_);
  json out = json::array();
  for (const auto& f : scan(root_ / ".trash", true))
    out.push_back({{"key", f.path}, {"title", title_of(f.path)}, {"folder", folder_of(f.path.substr(kTrash.size()))}, {"batch", ""}, {"batch_name", ""}, {"at", f.at}, {"kind", "canvas"}});
  return out;
}

bool CanvasFiles::restore(const std::string& key) {
  std::lock_guard lock(mu_);
  // the key comes from a request: only ever use one we found ourselves
  for (const auto& f : scan(root_ / ".trash", true)) {
    if (f.path != key) continue;
    const fs::path to = root_ / paths::from(free_path(folder_of(key.substr(kTrash.size())), title_of(key)));
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    fs::rename(root_ / paths::from(key), to, ec);
    return !ec;
  }
  return false;
}

bool CanvasFiles::purge(const std::string& key) {
  std::lock_guard lock(mu_);
  std::error_code ec;
  for (const auto& f : scan(root_ / ".trash", true))
    if (f.path == key) return fs::remove(root_ / paths::from(key), ec);
  return false;
}

fs::path CanvasFiles::media(const std::string& path, std::string& type) {
  static const std::map<std::string, std::string> types = {
      {".png", "image/png"},   {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"}, {".gif", "image/gif"}, {".webp", "image/webp"},
      {".avif", "image/avif"}, {".bmp", "image/bmp"},  {".svg", "image/svg+xml"}, {".pdf", "application/pdf"}};
  const fs::path file = root_ / paths::from(path);
  const size_t dot = path.rfind('.');
  const auto t = types.find(dot == std::string::npos ? "" : fold_case(path.substr(dot)));
  std::error_code ec;
  if (!plain_path(path) || t == types.end() || !fs::is_regular_file(file, ec) || !stays_inside(root_, file)) throw ServiceError(404, "file not found");
  type = t->second;
  return file;
}
