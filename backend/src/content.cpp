#include "content.hpp"

#include <sstream>

#include "passages.hpp"

using json = nlohmann::json;

namespace {

bool is_list(const json& n) {
  const std::string t = n.value("type", "");
  return t == "bulletList" || t == "orderedList" || t == "taskList";
}

bool is_textblock(const json& n) {
  const std::string t = n.value("type", "");
  return t == "paragraph" || t == "heading";
}

std::string trim(std::string s) {
  const char* ws = " \t\n\r";
  s.erase(0, s.find_first_not_of(ws));
  s.erase(s.find_last_not_of(ws) + 1);
  return s;
}

// Text of inline content (text nodes, hard breaks, inline atoms).
bool is_code(const json& text) {
  if (!text.contains("marks") || !text["marks"].is_array()) return false;
  for (const auto& m : text["marks"])
    if (m.is_object() && m.value("type", "") == "code") return true;
  return false;
}

// Inline code is never syntax, as in the editor: "write `>>` in between" is no card. Its markers become
// control characters of the same length until the line is taken apart.
constexpr std::pair<const char*, const char*> kMarkers[] = {{">>", "\x01\x01"}, {"::", "\x02\x02"}, {"{{", "\x03\x03"}, {"}}", "\x04\x04"}};

void swap_markers(std::string& s, bool hide) {
  for (const auto& [plain, hidden] : kMarkers) {
    const char *from = hide ? plain : hidden, *to = hide ? hidden : plain;
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + 2)) s.replace(at, 2, to);
  }
}

std::string inline_text(const json& node, bool hide_code = false) {
  std::string out;
  if (!node.contains("content")) return out;
  for (const auto& c : node["content"]) {
    const std::string t = c.value("type", "");
    if (t == "text") {
      std::string text = c.value("text", "");
      if (hide_code && is_code(c)) swap_markers(text, true);
      out += text;
    }
    else if (t == "hardBreak") out += '\n';
    else if (t == "inlineMath") out += "$" + c.value("attrs", json::object()).value("latex", "") + "$";
    else if (c.contains("content")) out += inline_text(c, hide_code);
  }
  return out;
}

}  // namespace

std::string str_attr(const json& attrs, const char* key) {
  const auto it = attrs.find(key);
  return it != attrs.end() && it->is_string() ? it->get<std::string>() : "";
}

std::string cell_text(const json& prop, const json& value) {
  if (value.is_null()) return "";
  if (value.is_string()) {
    // select / status store option ids
    for (const auto& o : prop.value("options", json::array()))
      if (o.value("id", "") == value.get<std::string>()) return o.value("name", "");
    return value.get<std::string>();
  }
  if (value.is_boolean()) return value.get<bool>() ? prop.value("name", "") : "";
  if (value.is_number()) return value.dump();
  if (value.is_array()) {
    std::string s;
    for (const auto& v : value) {
      std::string part = cell_text(prop, v);
      if (!part.empty()) s += (s.empty() ? "" : ", ") + part;
    }
    return s;
  }
  return "";
}

std::string database_text(const json& attrs) {
  std::string out = attrs.value("title", "");
  if (!out.empty()) out += '\n';
  const auto& props = attrs.value("properties", json::array());
  for (const auto& row : attrs.value("rows", json::array())) {
    std::string line;
    const auto& cells = row.value("cells", json::object());
    for (const auto& p : props) {
      if (p.value("type", "") == "formula") continue;
      auto it = cells.find(p.value("id", ""));
      if (it == cells.end()) continue;
      std::string v = cell_text(p, *it);
      if (!v.empty()) line += (line.empty() ? "" : " · ") + v;
    }
    if (!line.empty()) out += line + '\n';
  }
  return out;
}

namespace {

void collect_text(const json& node, std::string& out) {
  const std::string t = node.value("type", "");
  if (t == "text") {
    out += node.value("text", "");
    return;
  }
  if (t == "hardBreak") {
    out += '\n';
    return;
  }
  if (t == "image") {
    const auto& a = node.value("attrs", json::object());
    std::string alt = str_attr(a, "alt");
    if (!alt.empty()) out += alt + '\n';
    return;
  }
  if (t == "inlineMath" || t == "blockMath") {
    std::string latex = node.value("attrs", json::object()).value("latex", "");
    out += t == "inlineMath" ? "$" + latex + "$" : "$$" + latex + "$$\n";
    return;
  }
  if (t == "mermaid") {
    const auto& a = node.value("attrs", json::object());
    if (a.contains("code") && a["code"].is_string()) out += a["code"].get<std::string>() + '\n';
    return;
  }
  if (t == "pageLink") {
    // Subpage blocks count as links, so they show up in the graph and backlinks.
    std::string title = node.value("attrs", json::object()).value("title", "");
    if (!title.empty()) out += "[[" + title + "]]\n";
    return;
  }
  if (t == "database") {
    out += database_text(node.value("attrs", json::object()));
    return;
  }
  if (node.contains("content"))
    for (const auto& c : node["content"]) collect_text(c, out);
  if (t == "paragraph" || t == "heading" || t == "codeBlock" || t == "tableCell" || t == "tableHeader" ||
      t == "listItem") {
    if (!out.empty() && out.back() != '\n') out += '\n';
  }
}

std::vector<std::string> list_items(const json& list) {
  std::vector<std::string> items;
  for (const auto& li : list.value("content", json::array())) {
    std::string s;
    collect_text(li, s);
    s = trim(s);
    if (!s.empty()) items.push_back(s);
  }
  return items;
}

// Finds a separator that stands on its own ("a >> b", "a >>"), so code like
// "std::vector" or "x>>2" in normal prose is not mistaken for a card.
size_t find_separator(const std::string& text, const std::string& sep) {
  for (size_t pos = text.find(sep); pos != std::string::npos; pos = text.find(sep, pos + 1)) {
    bool left_ok = pos > 0 && text[pos - 1] == ' ';
    size_t after = pos + sep.size();
    bool right_ok = after == text.size() || text[after] == ' ' || text[after] == '\n';
    if (left_ok && right_ok) return pos;
  }
  return std::string::npos;
}

void handle_block(const std::string& raw, const std::vector<std::string>& children, std::vector<CardDraft>& out) {
  std::string text = trim(raw);
  if (text.empty()) return;
  const auto shown = [](std::string s) { return swap_markers(s, false), s; };

  // Cloze: "Die {{Mitochondrien}} sind die {{Kraftwerke}} der Zelle"
  if (text.find("{{") != std::string::npos) {
    json segments = json::array();
    std::string front;
    size_t pos = 0;
    int gaps = 0;
    while (pos < text.size()) {
      size_t open = text.find("{{", pos);
      size_t close = open == std::string::npos ? std::string::npos : text.find("}}", open + 2);
      if (open == std::string::npos || close == std::string::npos) {
        segments.push_back({{"text", text.substr(pos)}});
        front += text.substr(pos);
        break;
      }
      if (open > pos) {
        segments.push_back({{"text", text.substr(pos, open - pos)}});
        front += text.substr(pos, open - pos);
      }
      std::string hidden = text.substr(open + 2, close - open - 2);
      segments.push_back({{"cloze", hidden}});
      front += "[…]";
      ++gaps;
      pos = close + 2;
    }
    if (gaps > 0) {
      for (auto& part : segments)
        for (auto& [_, value] : part.items()) value = shown(value);
      out.push_back({"cloze:" + shown(text), "cloze", shown(front), {{"segments", segments}}});
    }
    return;
  }

  auto make = [&](const std::string& sep, bool reverse) {
    size_t p = find_separator(text, sep);
    if (p == std::string::npos) return false;
    std::string front = shown(trim(text.substr(0, p)));
    std::string back = shown(trim(text.substr(p + sep.size())));
    if (front.empty()) return true;
    if (back.empty()) {
      if (!children.empty()) out.push_back({"list:" + front, "list", front, {{"items", children}}});
      return true;
    }
    out.push_back({"basic:" + front, "basic", front, {{"back", back}}});
    if (reverse) out.push_back({"reverse:" + front, "reverse", back, {{"back", front}}});
    return true;
  };
  if (!make(">>", false)) make("::", true);
}

// The first link to a page of a PDF in the vault: {url, label}, null if there is none.
json pdf_link(const json& node) {
  if (node.value("type", "") == "text" && node.contains("marks") && node["marks"].is_array())
    for (const auto& m : node["marks"]) {
      if (!m.is_object() || m.value("type", "") != "link" || !m.contains("attrs") || !m["attrs"].is_object()) continue;
      const json href = m["attrs"].value("href", json());
      if (!href.is_string() || href.get_ref<const std::string&>().size() > 2000) continue;
      const auto link = parse_file_link(href.get<std::string>());
      if (link && fold_case(link->name).ends_with(".pdf") && link->fragment.rfind("page=", 0) == 0)
        return {{"url", file_url(link->name) + "#" + link->fragment}, {"label", node.value("text", "")}};
    }
  if (node.contains("content") && node["content"].is_array())
    for (const auto& c : node["content"])
      if (json l = pdf_link(c); !l.is_null()) return l;
  return nullptr;
}

// Remembers where in a PDF cards come from: a quote with a link stands above its cards (perhaps with
// one comment in between), a line "Quelle: link" stands below or above them.
class Sources {
 public:
  void block(const json& n, std::vector<CardDraft>& cards, size_t before) {
    const std::string type = n.value("type", "");
    const json link = type == "blockquote" || type == "paragraph" || is_list(n) ? pdf_link(n) : json();
    if (cards.size() > before) {
      const json& from = !link.is_null() ? link : above_;
      for (size_t i = before; i < cards.size(); ++i)
        if (!from.is_null()) cards[i].data["source"] = from;
      if (run_ == none) run_ = before;
      comment_allowed_ = false;
      return;
    }
    const std::string text = type == "paragraph" ? trim(inline_text(n)) : "";
    if (type == "paragraph" && text.empty()) return;
    if (is_list(n) && run_ != none) return;  // the answers of the card above
    if (type == "blockquote" && !link.is_null()) {
      above_ = link, run_ = none, comment_allowed_ = true;
    } else if (!link.is_null() && text.size() <= link["label"].get_ref<const std::string&>().size() + 12) {
      if (run_ != none) {
        for (size_t i = run_; i < cards.size(); ++i)
          if (!cards[i].data.contains("source")) cards[i].data["source"] = link;
        above_ = nullptr;
      } else {
        above_ = link;
      }
      run_ = none, comment_allowed_ = false;
    } else if (comment_allowed_ && type == "paragraph") {
      comment_allowed_ = false;
    } else {
      above_ = nullptr, run_ = none, comment_allowed_ = false;
    }
  }

 private:
  static constexpr size_t none = static_cast<size_t>(-1);
  json above_;
  size_t run_ = none;  // first of the cards directly above
  bool comment_allowed_ = false;
};

void walk(const json& nodes, std::vector<CardDraft>& out) {
  if (!nodes.is_array()) return;
  Sources sources;
  size_t before = out.size();
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (i > 0) sources.block(nodes[i - 1], out, before);
    before = out.size();
    const json& n = nodes[i];
    if (is_textblock(n)) {
      std::vector<std::string> children;
      if (i + 1 < nodes.size() && is_list(nodes[i + 1])) children = list_items(nodes[i + 1]);
      handle_block(inline_text(n, true), children, out);
    } else if (is_list(n)) {
      for (const auto& li : n.value("content", json::array())) {
        const auto& parts = li.value("content", json::array());
        // A list item is "paragraph [nested list]"; the nested list holds the answers.
        for (size_t k = 0; k < parts.size(); ++k) {
          if (!is_textblock(parts[k])) continue;
          std::vector<std::string> children;
          if (k + 1 < parts.size() && is_list(parts[k + 1])) children = list_items(parts[k + 1]);
          handle_block(inline_text(parts[k], true), children, out);
        }
        for (const auto& p : parts)
          if (!is_textblock(p)) walk(json::array({p}), out);
      }
    } else if (n.value("type", "") == "image") {
      const json attrs = n.value("attrs", json::object());
      const json masks = attrs.value("occlusions", json::array());
      if (masks.is_array() && !masks.empty()) {
        std::string src = str_attr(attrs, "src");
        std::string alt = str_attr(attrs, "alt");
        out.push_back({"occlusion:" + src, "occlusion", alt.empty() ? "Bild" : alt, {{"src", src}, {"masks", masks}}});
      }
    } else if (n.value("type", "") != "codeBlock" && n.contains("content")) {
      walk(n["content"], out);
    }
  }
  if (!nodes.empty()) sources.block(nodes.back(), out, before);
}

json text_to_doc(const std::string& text) {
  json blocks = json::array();
  json list;
  std::istringstream in(text);
  std::string line;
  auto para = [](const std::string& s) {
    json p = {{"type", "paragraph"}};
    if (!s.empty()) p["content"] = json::array({{{"type", "text"}, {"text", s}}});
    return p;
  };
  auto flush_list = [&] {
    if (!list.is_null()) blocks.push_back(list);
    list = nullptr;
  };
  while (std::getline(in, line)) {
    std::string t = trim(line);
    if (t.rfind("- ", 0) == 0 || t.rfind("* ", 0) == 0) {
      if (list.is_null()) list = {{"type", "bulletList"}, {"content", json::array()}};
      list["content"].push_back({{"type", "listItem"}, {"content", json::array({para(trim(t.substr(2)))})}});
    } else {
      flush_list();
      blocks.push_back(para(line));
    }
  }
  flush_list();
  return {{"type", "doc"}, {"content", blocks}};
}

}  // namespace

json parse_content(const std::string& content) {
  if (!content.empty() && content.front() == '{') {
    auto j = json::parse(content, nullptr, false);
    if (!j.is_discarded() && j.is_object() && j.value("type", "") == "doc") return j;
  }
  return text_to_doc(content);
}

std::string plain_text(const json& doc) {
  std::string out;
  collect_text(doc, out);
  return trim(out);
}

std::vector<CardDraft> extract_cards(const json& doc) {
  std::vector<CardDraft> out;
  walk(doc.value("content", json::array()), out);
  return out;
}
