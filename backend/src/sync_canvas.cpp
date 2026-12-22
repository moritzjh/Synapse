#include "sync_canvas.hpp"

#include <cctype>
#include <json.hpp>
#include <map>
#include <set>

#include "canvas_files.hpp"
#include "vault.hpp"

using ordered = nlohmann::ordered_json;

namespace sync_canvas {
namespace {

const std::string kExt = ".canvas", kFolder = "attachments/";

// Fields where the newer value may simply win: nobody loses words by it.
bool is_look(const std::string& field) {
  static const std::set<std::string> look = {"x", "y", "width", "height", "color", "fromSide", "toSide", "fromEnd", "toEnd", "backgroundStyle"};
  return look.count(field) != 0;
}

struct List {
  std::vector<std::string> order;
  std::map<std::string, ordered> by_id;
};

// Nothing if an entry has no id or two have the same: then there is no telling what belongs together.
std::optional<List> list_of(const ordered& canvas, const char* key) {
  List out;
  if (!canvas.contains(key)) return out;
  for (const auto& e : canvas[key]) {
    if (!e.is_object() || !e.contains("id") || !e["id"].is_string()) return std::nullopt;
    const std::string id = e["id"];
    if (!out.by_id.emplace(id, e).second) return std::nullopt;
    out.order.push_back(id);
  }
  return out;
}

const ordered* field(const ordered* o, const std::string& key) {
  if (!o || !o->is_object()) return nullptr;
  const auto it = o->find(key);
  return it == o->end() ? nullptr : &*it;
}

bool equal(const ordered* a, const ordered* b) { return a && b ? nlohmann::json(*a) == nlohmann::json(*b) : a == b; }

// Field by field. `skip`: fields that are merged elsewhere.
ordered merge_fields(const ordered* base, const ordered& ours, const ordered& theirs, bool theirs_newer, bool& conflict, const std::set<std::string>& skip = {}) {
  ordered out = ordered::object();
  auto decide = [&](const std::string& key) {
    if (skip.count(key)) return;
    const ordered *b = field(base, key), *l = field(&ours, key), *r = field(&theirs, key);
    const ordered* v = l;
    if (!equal(l, r) && !equal(r, b)) {
      if (equal(l, b)) v = r;
      else if (is_look(key)) v = theirs_newer ? r : l;
      else conflict = true, v = l ? l : r;
    }
    if (v) out[key] = *v;
  };
  for (const auto& [key, _] : ours.items()) decide(key);
  for (const auto& [key, _] : theirs.items())
    if (!ours.contains(key)) decide(key);
  return out;
}

const ordered* entry(const List& l, const std::string& id) {
  const auto it = l.by_id.find(id);
  return it == l.by_id.end() ? nullptr : &it->second;
}

List merge_lists(const List& base, const List& ours, const List& theirs, bool theirs_newer, bool& conflict) {
  List out;
  auto keep = [&](const std::string& id, ordered e) {
    out.order.push_back(id);
    out.by_id.emplace(id, std::move(e));
  };
  for (const auto& id : ours.order) {
    const ordered *b = entry(base, id), *l = entry(ours, id), *r = entry(theirs, id);
    if (r) keep(id, merge_fields(b, *l, *r, theirs_newer, conflict));
    else if (!b || !equal(l, b)) keep(id, *l);  // new here, or changed here and deleted there
  }
  for (const auto& id : theirs.order) {
    if (entry(ours, id)) continue;
    const ordered *b = entry(base, id), *r = entry(theirs, id);
    if (!b || !equal(r, b)) keep(id, *r);
  }
  return out;
}

ordered array_of(const List& l) {
  ordered out = ordered::array();
  for (const auto& id : l.order) out.push_back(l.by_id.at(id));
  return out;
}

int hex(char c) { return std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::isxdigit(static_cast<unsigned char>(c)) ? std::tolower(static_cast<unsigned char>(c)) - 'a' + 10 : -1; }

std::string unescaped(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) out += static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2])), i += 2;
    else out += s[i];
  }
  return out;
}

// Markdown in a text card: ![](attachments/picture.png), ![[attachments/picture.png|300]]
std::string in_markdown(const std::string& text, const std::function<std::string(const std::string&)>& name) {
  std::string out;
  size_t at = 0;
  for (size_t hit; (hit = text.find(kFolder, at)) != std::string::npos;) {
    const size_t from = hit + kFolder.size(), to = std::min(text.find_first_of(")]|#<>\"\n", from), text.size());
    const std::string raw = text.substr(from, to - from), old = unescaped(raw), now = name(old);
    out += text.substr(at, from - at) + (now == old ? raw : now);
    at = to;
  }
  return out + text.substr(at);
}

// Calls `name` for every attachment on the canvas and puts in what it returns.
void each_file(ordered& canvas, const std::function<std::string(const std::string&)>& name) {
  if (!canvas.contains("nodes")) return;
  for (auto& n : canvas["nodes"]) {
    if (!n.is_object()) continue;
    for (const char* key : {"file", "background"}) {
      if (!n.contains(key) || !n[key].is_string()) continue;
      const std::string s = n[key];
      if (s.rfind(kFolder, 0) == 0) n[key] = kFolder + name(s.substr(kFolder.size()));
    }
    if (n.contains("text") && n["text"].is_string()) n["text"] = in_markdown(n["text"].get<std::string>(), name);
  }
}

}  // namespace

bool is_path(const std::string& path) {
  if (path.size() <= kExt.size() || path.size() > 2000 || path.compare(path.size() - kExt.size(), kExt.size(), kExt) != 0) return false;
  const std::string stem = path.substr(0, path.size() - kExt.size());
  if (Vault::clean_folder(stem) != stem || stem.rfind("node_modules/", 0) == 0 || stem.find("/node_modules/") != std::string::npos) return false;
  try {
    (void)nlohmann::json(path).dump();  // throws if it is not UTF-8
  } catch (const nlohmann::json::exception&) {
    return false;
  }
  return true;
}

std::optional<Merged> merge(const std::string& base, const std::string& ours, const std::string& theirs, bool theirs_newer) {
  const ordered b = CanvasFiles::parsed(base), l = CanvasFiles::parsed(ours), r = CanvasFiles::parsed(theirs);
  if (b.is_discarded() || l.is_discarded() || r.is_discarded()) return std::nullopt;
  const auto bn = list_of(b, "nodes"), ln = list_of(l, "nodes"), rn = list_of(r, "nodes");
  const auto be = list_of(b, "edges"), le = list_of(l, "edges"), re = list_of(r, "edges");
  if (!bn || !ln || !rn || !be || !le || !re) return std::nullopt;

  Merged out;
  List nodes = merge_lists(*bn, *ln, *rn, theirs_newer, out.conflict);
  const List edges = merge_lists(*be, *le, *re, theirs_newer, out.conflict);
  // An arrow that stays needs its cards, also if the other device deleted one of them.
  for (const auto& id : edges.order) {
    for (const char* end : {"fromNode", "toNode"}) {
      const ordered& e = edges.by_id.at(id);
      if (!e.contains(end) || !e[end].is_string()) continue;
      const std::string card = e[end];
      if (entry(nodes, card)) continue;
      const ordered* back = entry(*ln, card) ? entry(*ln, card) : entry(*rn, card);
      if (back) nodes.order.push_back(card), nodes.by_id.emplace(card, *back);
    }
  }
  ordered all = merge_fields(&b, l, r, theirs_newer, out.conflict, {"nodes", "edges"});
  all["nodes"] = array_of(nodes);
  all["edges"] = array_of(edges);
  out.text = CanvasFiles::formatted(all);
  return out;
}

bool same(const std::string& a, const std::string& b) {
  const ordered x = CanvasFiles::parsed(a), y = CanvasFiles::parsed(b);
  return !x.is_discarded() && !y.is_discarded() && nlohmann::json(x) == nlohmann::json(y);
}

std::vector<std::string> files(const std::string& text) {
  if (text.find(kFolder) == std::string::npos) return {};
  ordered canvas = CanvasFiles::parsed(text);
  if (canvas.is_discarded()) return {};
  std::set<std::string> names;
  each_file(canvas, [&](const std::string& n) { return names.insert(n), n; });
  return {names.begin(), names.end()};
}

std::string rename_files(const std::string& text, const std::function<std::string(const std::string&)>& name) {
  ordered canvas = CanvasFiles::parsed(text);
  if (canvas.is_discarded()) return text;
  each_file(canvas, name);
  return CanvasFiles::formatted(canvas);
}

}  // namespace sync_canvas
