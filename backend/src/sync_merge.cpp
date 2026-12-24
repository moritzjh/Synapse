#include "sync_merge.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using json = nlohmann::json;

namespace merge {
namespace {

using Nodes = std::vector<json>;

// Thrown inside a block that cannot be merged further; the block around it is then in conflict.
struct Unsure {};

std::string type_of(const json& n) { return n.is_object() && n.contains("type") && n["type"].is_string() ? n["type"].get<std::string>() : ""; }

Nodes children(const json& n) {
  if (!n.is_object() || !n.contains("content") || !n["content"].is_array()) return {};
  return n["content"].get<Nodes>();
}

bool is_default(const std::string& key, const json& v) {
  if (v.is_null()) return true;
  if (key == "checked" || key == "open") return v == false;
  return (key == "start" || key == "colspan" || key == "rowspan") && v == 1;
}

json normal(const json& n) {
  if (n.is_array()) {
    json out = json::array();
    for (const auto& x : n) {
      json one = normal(x);
      // the same run of text, only cut into pieces
      if (!out.empty() && type_of(one) == "text" && type_of(out.back()) == "text" && one.contains("text") && out.back().contains("text") &&
          one["text"].is_string() && out.back()["text"].is_string() && one.value("marks", json()) == out.back().value("marks", json()))
        out.back()["text"] = out.back()["text"].get<std::string>() + one["text"].get<std::string>();
      else
        out.push_back(std::move(one));
    }
    return out;
  }
  if (!n.is_object()) return n;
  json out = json::object();
  for (const auto& [k, v] : n.items()) {
    if (k == "attrs" && v.is_object()) {
      json attrs = json::object();
      for (const auto& [a, x] : v.items())
        if (!is_default(a, x)) attrs[a] = x;
      if (!attrs.empty()) out[k] = attrs;
    } else if ((k == "content" || k == "marks") && v.is_array()) {
      if (!v.empty()) out[k] = normal(v);
    } else {
      out[k] = v;
    }
  }
  return out;
}

std::string key_of(const json& n) { return normal(n).dump(-1, ' ', false, json::error_handler_t::replace); }

// Numbers instead of texts, so that comparing blocks is cheap.
class Ids {
 public:
  std::vector<int> of(const Nodes& nodes) {
    std::vector<int> out;
    for (const auto& n : nodes) out.push_back(known_.emplace(key_of(n), static_cast<int>(known_.size())).first->second);
    return out;
  }

 private:
  std::unordered_map<std::string, int> known_;
};

// Pairs (i, j) of equal entries in order, as many as possible.
std::vector<std::pair<int, int>> common(const std::vector<int>& a, const std::vector<int>& b) {
  size_t head = 0, ae = a.size(), be = b.size();
  while (head < ae && head < be && a[head] == b[head]) ++head;
  while (ae > head && be > head && a[ae - 1] == b[be - 1]) --ae, --be;
  std::vector<std::pair<int, int>> out;
  for (size_t i = 0; i < head; ++i) out.emplace_back(static_cast<int>(i), static_cast<int>(i));
  const size_t n = ae - head, m = be - head;
  if (n && m) {
    if (n * m > 16'000'000) throw Unsure{};  // thousands of changed blocks on both sides
    std::vector<uint16_t> best((n + 1) * (m + 1), 0);
    auto at = [&](size_t i, size_t j) -> uint16_t& { return best[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;)
      for (size_t j = m; j-- > 0;)
        at(i, j) = a[head + i] == b[head + j] ? static_cast<uint16_t>(at(i + 1, j + 1) + 1) : std::max(at(i + 1, j), at(i, j + 1));
    for (size_t i = 0, j = 0; i < n && j < m;) {
      if (a[head + i] == b[head + j]) out.emplace_back(static_cast<int>(head + i++), static_cast<int>(head + j++));
      else if (at(i + 1, j) >= at(i, j + 1)) ++i;
      else ++j;
    }
  }
  for (size_t i = ae; i < a.size(); ++i) out.emplace_back(static_cast<int>(i), static_cast<int>(be + i - ae));
  return out;
}

void collect_words(const json& n, std::unordered_set<std::string>& out) {
  if (n.is_string()) {
    std::string word;
    for (const char c : n.get<std::string>() + " ") {
      const auto u = static_cast<unsigned char>(c);
      if (std::isalnum(u) || u >= 0x80) word += c;
      else if (!word.empty()) out.insert(std::exchange(word, ""));
    }
  } else if (n.is_array()) {
    for (const auto& x : n) collect_words(x, out);
  } else if (n.is_object()) {
    for (const auto& [k, v] : n.items())
      if (k != "type") collect_words(v, out);
  }
}

// 0…1: is `b` an edited `a`, or something else?
double likeness(const json& a, const json& b) {
  if (type_of(a) != type_of(b)) return 0;
  const json none = json::object();
  const auto id = [&](const json& n) { return n.contains("attrs") && n["attrs"].is_object() ? n["attrs"].value("id", json()) : json(); };
  if (type_of(a) == "database") return id(a) == id(b) ? 1 : 0;
  std::unordered_set<std::string> x, y;
  collect_words(a, x), collect_words(b, y);
  if (x.empty() || y.empty()) return 0.5;
  size_t shared = 0;
  for (const auto& w : x) shared += y.count(w);
  return static_cast<double>(shared) / static_cast<double>(std::max(x.size(), y.size()));
}

// What one side did to the base: per block kept (index of the same block), edited or gone, and what it added
// before block i (or at the end).
struct Script {
  enum { Kept, Edited, Gone };
  std::vector<int> what;
  std::vector<json> edited;
  std::vector<Nodes> added;
};

Script script(const Nodes& base, const std::vector<int>& bi, const Nodes& side, const std::vector<int>& si) {
  const int n = static_cast<int>(base.size());
  Script s{std::vector<int>(n, Script::Gone), std::vector<json>(n), std::vector<Nodes>(n + 1)};
  auto pairs = common(bi, si);
  pairs.emplace_back(n, static_cast<int>(side.size()));
  int b = 0, r = 0;
  for (const auto& [be, re] : pairs) {
    // Between two unchanged blocks: which of the new blocks is an edited old one? The best pairs in order.
    const int nb = be - b, nr = re - r;
    std::vector<std::vector<double>> best(nb + 1, std::vector<double>(nr + 1, 0)), like(nb, std::vector<double>(nr, 0));
    const bool one_to_one = nb == nr && static_cast<int64_t>(nb) * nr <= 4;
    if (static_cast<int64_t>(nb) * nr > 250'000) throw Unsure{};
    for (int i = nb; i-- > 0;)
      for (int j = nr; j-- > 0;) {
        const json &x = base[b + i], &y = side[r + j];
        double v = likeness(x, y);
        // a short block rewritten in its place is an edit, too, even if no word is left; another database is another one
        if (one_to_one && i == j && type_of(x) == type_of(y) && type_of(x) != "database") v = std::max(v, 0.3);
        like[i][j] = v < 0.3 ? 0 : v;
        best[i][j] = std::max({best[i + 1][j], best[i][j + 1], like[i][j] > 0 ? best[i + 1][j + 1] + like[i][j] : 0.0});
      }
    int i = 0, j = 0;
    while (i < nb && j < nr) {
      if (like[i][j] > 0 && best[i][j] == best[i + 1][j + 1] + like[i][j]) {
        s.what[b + i] = Script::Edited;
        s.edited[b + i] = side[r + j];
        ++i, ++j;
      } else if (best[i][j] == best[i][j + 1]) {
        s.added[b + i].push_back(side[r + j++]);
      } else {
        ++i;
      }
    }
    for (; j < nr; ++j) s.added[b + i].push_back(side[r + j]);
    if (be < n) s.what[be] = Script::Kept;
    b = be + 1, r = re + 1;
  }
  return s;
}

struct Merger {
  bool theirs_newer;
  int conflicts = 0;

  // One value that cannot be merged further.
  const json& value(const json& b, const json& l, const json& r) const {
    if (l == r || r == b) return l;
    if (l == b) return r;
    return theirs_newer ? r : l;
  }

  // Both sides added something at the same place: everything stays, what is the same only once.
  Nodes both(const Nodes& l, const Nodes& r) {
    if (l.empty()) return r;
    if (r.empty()) return l;
    Ids ids;
    const auto li = ids.of(l), ri = ids.of(r);
    Nodes out;
    size_t i = 0, j = 0;
    auto pairs = common(li, ri);
    pairs.emplace_back(static_cast<int>(l.size()), static_cast<int>(r.size()));
    for (const auto& [a, b] : pairs) {
      while (i < static_cast<size_t>(a)) out.push_back(l[i++]);
      while (j < static_cast<size_t>(b)) out.push_back(r[j++]);
      if (i < l.size()) out.push_back(l[i]);
      ++i, ++j;
    }
    return out;
  }

  // The same new block at two different places is one that both got from a third device, or that both moved.
  static void drop_known(const Script& ours, Script& theirs) {
    std::map<std::string, int> known;
    for (const auto& nodes : ours.added)
      for (const auto& n : nodes)
        if (has_words(n)) ++known[key_of(n)];
    if (known.empty()) return;
    // first what `both` is going to find at the same place anyway
    for (size_t i = 0; i < ours.added.size(); ++i) {
      Ids ids;
      const auto li = ids.of(ours.added[i]), ri = ids.of(theirs.added[i]);
      for (const auto& [a, _] : common(li, ri))
        if (const auto it = known.find(key_of(ours.added[i][static_cast<size_t>(a)])); it != known.end()) --it->second;
    }
    for (size_t i = 0; i < theirs.added.size(); ++i) {
      if (theirs.added[i].empty()) continue;
      Ids ids;
      const auto li = ids.of(ours.added[i]), ri = ids.of(theirs.added[i]);
      std::set<int> matched;
      for (const auto& [_, r] : common(li, ri)) matched.insert(r);
      Nodes rest;
      for (size_t j = 0; j < ri.size(); ++j) {
        const auto it = known.find(key_of(theirs.added[i][j]));
        if (!matched.count(static_cast<int>(j)) && it != known.end() && it->second > 0) --it->second;
        else rest.push_back(theirs.added[i][j]);
      }
      theirs.added[i] = rest;
    }
  }

  static bool has_words(const json& n) {
    std::unordered_set<std::string> words;
    collect_words(n.is_object() ? n.value("content", json()) : json(), words);
    return !words.empty();
  }

  // `boxes`: a conflict may be shown as a box right here. Otherwise the block around it has to be.
  Nodes sequence(const Nodes& b, const Nodes& l, const Nodes& r, bool boxes) {
    Ids ids;
    const auto bi = ids.of(b), li = ids.of(l), ri = ids.of(r);
    if (li == ri || ri == bi) return l;
    if (li == bi) return r;
    const Script ours = script(b, bi, l, li);
    Script theirs = script(b, bi, r, ri);
    drop_known(ours, theirs);
    Nodes out;
    auto add = [&](Nodes nodes) { out.insert(out.end(), nodes.begin(), nodes.end()); };
    for (size_t i = 0;; ++i) {
      add(both(ours.added[i], theirs.added[i]));
      if (i == b.size()) break;
      const int x = ours.what[i], y = theirs.what[i];
      if (x == Script::Edited && y == Script::Edited) add(pair(b[i], ours.edited[i], theirs.edited[i], boxes));
      else if (x == Script::Edited) out.push_back(ours.edited[i]);  // even if the other side deleted it
      else if (y == Script::Edited) out.push_back(theirs.edited[i]);
      else if (x == Script::Kept && y == Script::Kept) out.push_back(b[i]);
    }
    return at_most_as_often(out, {&b, &l, &r});
  }

  // The two sides may be lined up differently with what they had in common: then one and the same block can come out
  // as new from one side and as changed from the other. Nobody had it twice, so once is enough.
  static Nodes at_most_as_often(const Nodes& merged, const std::vector<const Nodes*>& versions) {
    std::map<std::string, int> allowed;
    for (const Nodes* v : versions) {
      std::map<std::string, int> count;
      for (const auto& n : *v) ++count[key_of(n)];
      for (const auto& [k, c] : count) allowed[k] = std::max(allowed[k], c);
    }
    Nodes out;
    for (const auto& n : merged) {
      const auto it = allowed.find(key_of(n));  // a block that is itself merged is in none of them
      if (it != allowed.end() && has_words(n) && --it->second < 0) continue;
      out.push_back(n);
    }
    return out;
  }

  Nodes pair(const json& b, const json& l, const json& r, bool boxes) {
    if (key_of(l) == key_of(r)) return {l};
    const int before = conflicts;
    try {
      return {block(b, l, r)};
    } catch (const Unsure&) {
      conflicts = before;
      if (!boxes) throw;
    }
    ++conflicts;
    json inside = json::array();
    inside.push_back(r);
    return {l, json{{"type", "callout"}, {"attrs", {{"kind", kConflict}}}, {"content", inside}}};
  }

  // Both sides changed this block.
  json block(const json& b, const json& l, const json& r) {
    const std::string type = type_of(l);
    if (type != type_of(b) || type != type_of(r)) throw Unsure{};
    static const json none = json::object();
    const auto attrs_of = [](const json& n) -> const json& { return n.contains("attrs") && n["attrs"].is_object() ? n["attrs"] : none; };
    json out = l;
    if (type == "database") {
      out["attrs"] = database(attrs_of(b), attrs_of(l), attrs_of(r));
      return out;
    }
    // the settings of a block (level of a heading, done or not) and what is in it are two things
    const json ba = normal({{"attrs", attrs_of(b)}}), la = normal({{"attrs", attrs_of(l)}}), ra = normal({{"attrs", attrs_of(r)}});
    if (la == ba || la == ra) {
      if (r.contains("attrs")) out["attrs"] = r["attrs"];
      else out.erase("attrs");
    } else if (ra != ba) {
      throw Unsure{};
    }
    const auto text = [](const json& n) { return normal(n.value("content", json::array())); };
    if (text(l) == text(b) || text(l) == text(r)) {
      if (r.contains("content")) out["content"] = r["content"];
      else out.erase("content");
      return out;
    }
    if (text(r) == text(b)) return out;

    static const std::set<std::string> free = {"blockquote", "callout", "detailsContent"}, item = {"listItem", "taskItem"},
                                       strict = {"bulletList", "orderedList", "taskList", "table", "tableRow", "tableCell", "tableHeader", "details"};
    const bool boxes = free.count(type) || item.count(type);
    if (!boxes && !strict.count(type)) throw Unsure{};
    const Nodes bc = children(b), lc = children(l), rc = children(r);
    const Nodes merged = sequence(bc, lc, rc, boxes);
    if (merged.empty()) throw Unsure{};
    if (item.count(type) && type_of(merged[0]) != "paragraph") throw Unsure{};
    if (type == "details" && (merged.size() != 2 || type_of(merged[0]) != "detailsSummary" || type_of(merged[1]) != "detailsContent")) throw Unsure{};
    if (type == "table") {
      const size_t cells = children(merged[0]).size();
      for (const auto& row : merged)
        if (children(row).size() != cells) throw Unsure{};
    }
    out["content"] = merged;
    return out;
  }

  // ---- databases: entries, properties, options and views have ids ----

  static std::map<std::string, const json*> by_id(const json& list) {
    std::map<std::string, const json*> out;
    for (const auto& x : list) {
      if (!x.is_object() || !x.contains("id") || !x["id"].is_string()) throw Unsure{};
      if (!out.emplace(x["id"].get<std::string>(), &x).second) throw Unsure{};
    }
    return out;
  }

  static json list_of(const json& o, const char* key) { return o.is_object() && o.contains(key) && o[key].is_array() ? o[key] : json::array(); }

  template <class One>
  json keyed(const json& b, const json& l, const json& r, One one) {
    if (l == r || r == b) return l;
    if (l == b) return r;
    const auto bm = by_id(b), lm = by_id(l), rm = by_id(r);
    auto find = [](const auto& m, const std::string& id) { auto it = m.find(id); return it == m.end() ? nullptr : it->second; };
    json out = json::array();
    std::set<std::string> done;
    auto put = [&](const std::string& id) {
      if (!done.insert(id).second) return;
      const json *x = find(bm, id), *y = find(lm, id), *z = find(rm, id);
      if (y && z) out.push_back(*y == *z ? *y : one(x ? *x : json(nullptr), *y, *z));
      else if (y && (!x || *y != *x)) out.push_back(*y);  // new, or changed here and deleted there
      else if (z && (!x || *z != *x)) out.push_back(*z);
    };
    // our order, and what is new there after the entry it follows
    std::map<std::string, std::vector<std::string>> after;
    std::string last;
    for (const auto& x : r) {
      const std::string id = x["id"];
      if (!lm.count(id)) after[last].push_back(id);
      else last = id;
    }
    for (const auto& id : after[""]) put(id);
    for (const auto& x : l) {
      const std::string id = x["id"];
      put(id);
      for (const auto& next : after[id]) put(next);
    }
    return out;
  }

  json fields(const json& b, const json& l, const json& r, const std::set<std::string>& skip = {}) {
    if (!l.is_object() || !r.is_object()) return value(b, l, r);
    const json base = b.is_object() ? b : json::object();
    json out = json::object();
    std::set<std::string> keys;
    for (const json* o : {&l, &r})
      for (const auto& [k, _] : o->items()) keys.insert(k);
    for (const auto& k : keys) {
      if (skip.count(k)) continue;
      const json none;
      const json &x = base.contains(k) ? base[k] : none, &y = l.contains(k) ? l[k] : none, &z = r.contains(k) ? r[k] : none;
      json v = value(x, y, z);
      if (!v.is_null() || (l.contains(k) && r.contains(k))) out[k] = v;
    }
    return out;
  }

  // Text that both sides typed into the same cell stays, both of it.
  json cell(const json& b, const json& l, const json& r) const {
    if (l != r && l != b && r != b) {
      if (l.is_string() && r.is_string() && !l.get<std::string>().empty() && !r.get<std::string>().empty())
        return l.get<std::string>() + " / " + r.get<std::string>();
      if (l.is_array() && r.is_array()) {  // several choices
        json out = json::array();
        const auto has = [](const json& list, const json& x) { return list.is_array() && std::find(list.begin(), list.end(), x) != list.end(); };
        for (const auto& x : l)
          if (has(r, x) || !has(b, x)) out.push_back(x);
        for (const auto& x : r)
          if (!has(l, x) && !has(b, x)) out.push_back(x);
        return out;
      }
      if (l.is_null()) return r;
      if (r.is_null()) return l;
    }
    return value(b, l, r);
  }

  json database(const json& b, const json& l, const json& r) {
    json out = fields(b, l, r, {"properties", "rows", "views"});
    // choices of a select are referred to by id: joining their texts would be wrong, so ask for the kind
    std::set<std::string> plain;
    for (const json* side : {&l, &r})
      for (const auto& p : list_of(*side, "properties"))
        if (p.is_object() && p.contains("id") && p["id"].is_string() && p.contains("type") && (p["type"] == "text" || p["type"] == "title")) plain.insert(p["id"].get<std::string>());

    out["properties"] = keyed(list_of(b, "properties"), list_of(l, "properties"), list_of(r, "properties"), [&](const json& x, const json& y, const json& z) {
      json p = fields(x, y, z, {"options"});
      if (y.contains("options") || z.contains("options"))
        p["options"] = keyed(list_of(x, "options"), list_of(y, "options"), list_of(z, "options"),
                             [&](const json& a, const json& c, const json& d) { return fields(a, c, d); });
      return p;
    });
    out["rows"] = keyed(list_of(b, "rows"), list_of(l, "rows"), list_of(r, "rows"), [&](const json& x, const json& y, const json& z) {
      json row = fields(x, y, z, {"cells"});
      const auto cells = [](const json& o) { return o.is_object() && o.contains("cells") && o["cells"].is_object() ? o["cells"] : json::object(); };
      const json xc = cells(x), yc = cells(y), zc = cells(z);
      std::set<std::string> keys;
      for (const json* o : {&yc, &zc})
        for (const auto& [k, _] : o->items()) keys.insert(k);
      row["cells"] = json::object();
      for (const auto& k : keys) {
        const json a = xc.value(k, json()), c = yc.value(k, json()), d = zc.value(k, json());
        const bool choice = c.is_string() && d.is_string() && !plain.count(k);
        row["cells"][k] = choice ? value(a, c, d) : cell(a, c, d);
      }
      return row;
    });
    out["views"] = keyed(list_of(b, "views"), list_of(l, "views"), list_of(r, "views"),
                         [&](const json& x, const json& y, const json& z) { return fields(x, y, z); });
    for (const char* k : {"properties", "rows", "views"})
      if (out[k].empty() && !l.contains(k) && !r.contains(k)) out.erase(k);
    return out;
  }
};

}  // namespace

bool same(const json& a, const json& b) { return normal(a) == normal(b); }

std::optional<Result> documents(const json& base, const json& ours, const json& theirs, bool theirs_newer) {
  try {
    const Nodes b = children(base), l = children(ours), r = children(theirs);
    if (std::max({b.size(), l.size(), r.size()}) > 60'000) return std::nullopt;
    Merger m{theirs_newer};
    const Nodes blocks = m.sequence(b, l, r, true);
    // One or two boxes are easy to look at. When most of a note is in conflict, two notes are clearer.
    if (m.conflicts > 2 && static_cast<size_t>(m.conflicts) * 2 > std::min(l.size(), r.size())) return std::nullopt;
    json doc = ours;
    doc["content"] = blocks;
    return Result{doc, m.conflicts};
  } catch (const Unsure&) {
    return std::nullopt;
  } catch (const json::exception&) {
    return std::nullopt;
  }
}

int count_conflicts(const json& n) {
  int found = 0;
  if (n.is_object() && type_of(n) == "callout" && n.contains("attrs") && n["attrs"].is_object() && n["attrs"].value("kind", json()) == kConflict) ++found;
  if (n.is_object() && n.contains("content") && n["content"].is_array())
    for (const auto& c : n["content"]) found += count_conflicts(c);
  return found;
}

}  // namespace merge
