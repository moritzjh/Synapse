#include "pdf_notes.hpp"

#include <algorithm>
#include <array>
#include <optional>

#include "content.hpp"
#include "markdown.hpp"
#include "passages.hpp"

using json = nlohmann::json;

namespace {

constexpr size_t kMaxText = 20'000;
constexpr size_t kMaxItems = 2000;
constexpr int kMaxPage = 5000;

[[noreturn]] void bad(const std::string& why) { throw ServiceError(400, why); }

std::string text_field(const json& j, const char* key, size_t max) {
  if (!j.contains(key) || j[key].is_null()) return "";
  if (!j[key].is_string()) bad(std::string(key) + " must be a string");
  std::string s = j[key].get<std::string>();
  if (s.size() > max) bad(std::string(key) + " is too long");
  std::erase(s, '\0');
  return s;
}

std::string type_of(const json& n) { return n.is_object() && n.contains("type") && n["type"].is_string() ? n["type"].get<std::string>() : ""; }

using Selection = std::array<int, 4>;

// "12,0,14,20"
std::optional<Selection> parse_selection(const std::string& s) {
  Selection out{};
  size_t part = 0, digits = 0;
  for (char c : s) {
    if (c == ',') {
      if (!digits || ++part > 3) return std::nullopt;
      digits = 0;
    } else if (c >= '0' && c <= '9' && digits < 6) {
      out[part] = out[part] * 10 + (c - '0');
      ++digits;
    } else {
      return std::nullopt;
    }
  }
  if (part != 3 || !digits) return std::nullopt;
  return out;
}

std::string color_of(const std::string& c) {
  for (const char* known : {"yellow", "green", "blue", "red"})
    if (c == known) return c;
  return "yellow";
}

std::string param(const std::string& fragment, const std::string& key) {
  for (size_t at = 0; at <= fragment.size();) {
    const size_t end = std::min(fragment.find('&', at), fragment.size());
    if (fragment.compare(at, key.size() + 1, key + "=") == 0) return fragment.substr(at + key.size() + 1, end - at - key.size() - 1);
    at = end + 1;
  }
  return "";
}

struct Mark {
  int page = 0;
  Selection selection{};
  std::string raw_selection, color, text;
  bool operator<(const Mark& o) const { return page != o.page ? page < o.page : selection < o.selection; }
};

std::string plain(const json& node) { return plain_text({{"type", "doc"}, {"content", json::array({node})}}); }

// The first link to this PDF below a node.
std::optional<FileLink> link_in(const json& node, const std::string& pdf) {
  if (type_of(node) == "text" && node.contains("marks") && node["marks"].is_array())
    for (const auto& m : node["marks"])
      if (type_of(m) == "link" && m.contains("attrs") && m["attrs"].is_object() && m["attrs"].contains("href") && m["attrs"]["href"].is_string())
        if (auto l = parse_file_link(m["attrs"]["href"].get<std::string>()); l && l->name == pdf) return l;
  if (node.is_object() && node.contains("content") && node["content"].is_array())
    for (const auto& c : node["content"])
      if (auto l = link_in(c, pdf)) return l;
  return std::nullopt;
}

// A quote whose last paragraph links to a place in the PDF.
std::optional<Mark> read_mark(const json& block, const std::string& pdf) {
  if (type_of(block) != "blockquote" || !block.contains("content") || !block["content"].is_array() || block["content"].empty()) return std::nullopt;
  const json& parts = block["content"];
  const auto link = link_in(parts.back(), pdf);
  if (!link) return std::nullopt;
  const std::string page = param(link->fragment, "page");
  const auto selection = parse_selection(param(link->fragment, "selection"));
  if (page.empty() || page.size() > 4 || page.find_first_not_of("0123456789") != std::string::npos || !selection) return std::nullopt;
  Mark m{std::stoi(page), *selection, param(link->fragment, "selection"), color_of(param(link->fragment, "color")), ""};
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    const std::string line = plain(parts[i]);
    if (!line.empty()) m.text += (m.text.empty() ? "" : "\n") + line;
  }
  return m;
}

// Text that comes from a PDF or a comment field must not turn into cards or links to notes by accident.
std::string harmless(std::string s) {
  const std::pair<const char*, const char*> changes[] = {{"{{", "{ {"}, {"[[", "[ ["}, {">>", "»"}, {" :: ", " ∷ "}};
  for (const auto& [from, to] : changes)
    for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + 1)) s.replace(p, std::char_traits<char>::length(from), to);
  return s;
}

json paragraph(const std::string& text) {
  json content = json::array();
  for (size_t at = 0; at <= text.size();) {
    const size_t end = std::min(text.find('\n', at), text.size());
    if (at > 0) content.push_back({{"type", "hardBreak"}});
    if (end > at) content.push_back({{"type", "text"}, {"text", text.substr(at, end - at)}});
    at = end + 1;
  }
  json p = {{"type", "paragraph"}};
  if (!content.empty()) p["content"] = content;
  return p;
}

json link_text(const std::string& label, const std::string& href) {
  json marks = json::array();
  marks.push_back({{"type", "link"}, {"attrs", {{"href", href}}}});
  return {{"type", "text"}, {"text", label}, {"marks", marks}};
}

std::string href_of(const std::string& pdf, const Mark& m) {
  return file_url(pdf) + "#page=" + std::to_string(m.page) + "&selection=" + m.raw_selection + "&color=" + m.color;
}

json quote(const std::string& pdf, const Mark& m, const std::string& label) {
  json content = json::array();
  for (size_t at = 0; at <= m.text.size();) {
    const size_t end = std::min(m.text.find('\n', at), m.text.size());
    if (end > at) content.push_back(paragraph(harmless(m.text.substr(at, end - at))));
    at = end + 1;
  }
  json last = {{"type", "paragraph"}, {"content", json::array()}};
  last["content"].push_back(link_text(label, href_of(pdf, m)));
  content.push_back(last);
  return {{"type", "blockquote"}, {"content", content}};
}

json source_line(const std::string& pdf, const Mark& m, const std::string& label, bool german) {
  json p = {{"type", "paragraph"}, {"content", json::array()}};
  p["content"].push_back({{"type", "text"}, {"text", german ? "Quelle: " : "Source: "}});
  p["content"].push_back(link_text(label, href_of(pdf, m)));
  return p;
}

bool has_cards(const json& block) {
  return !extract_cards({{"type", "doc"}, {"content", json::array({block})}}).empty();
}

// The paragraph right below a highlight, unless it is a card or something else.
bool is_comment(const json& block, const std::string& pdf) {
  if (type_of(block) != "paragraph" || link_in(block, pdf)) return false;
  const std::string text = plain(block);
  return !text.empty() && !has_cards(block) && !text.ends_with(" >>") && !text.ends_with(" ::");
}

// Everything up to the next highlight or heading belongs to the one at `at`.
size_t section_end(const json& blocks, size_t at, const std::string& pdf) {
  size_t end = at + 1;
  while (end < blocks.size() && type_of(blocks[end]) != "heading" && !read_mark(blocks[end], pdf)) ++end;
  return end;
}

std::optional<size_t> find_mark(const json& blocks, const std::string& pdf, const Mark& m) {
  for (size_t i = 0; i < blocks.size(); ++i)
    if (const auto here = read_mark(blocks[i], pdf); here && here->page == m.page && here->selection == m.selection) return i;
  return std::nullopt;
}

void insert_at(json& blocks, size_t at, json block) { blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(at), std::move(block)); }

Mark mark_from(const json& j) {
  if (!j.is_object()) bad("each highlight must be an object");
  if (!j.contains("page") || !j["page"].is_number_integer()) bad("page must be a number");
  const auto page = j["page"].get<int64_t>();
  if (page < 1 || page > kMaxPage) bad("no such page");
  const std::string raw = text_field(j, "selection", 40);
  const auto selection = parse_selection(raw);
  if (!selection) bad("selection must be four numbers");
  return {static_cast<int>(page), *selection, raw, color_of(text_field(j, "color", 20)), text_field(j, "text", kMaxText)};
}

// Puts a highlight where it belongs by its place in the PDF. Returns its position.
size_t add_mark(json& blocks, const std::string& pdf, const Mark& m, const std::string& comment, bool german) {
  if (const auto at = find_mark(blocks, pdf, m)) return *at;
  size_t at = blocks.size();
  for (size_t i = 0; i < blocks.size(); ++i)
    if (const auto here = read_mark(blocks[i], pdf); here && m < *here) {
      at = i;
      break;
    }
  while (at == blocks.size() && at > 0 && type_of(blocks[at - 1]) == "paragraph" && !blocks[at - 1].contains("content")) blocks.erase(--at);  // empty lines at the end
  insert_at(blocks, at, quote(pdf, m, (german ? "Seite " : "Page ") + std::to_string(m.page)));
  if (!comment.empty()) insert_at(blocks, at + 1, paragraph(harmless(comment)));
  return at;
}

std::string trimmed(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

}  // namespace

std::string PdfNotes::pdf_of(const json& body) const {
  const std::string pdf = text_field(body, "pdf", 1000);
  if (!has_pdf_(pdf)) throw ServiceError(404, "PDF not found");
  return pdf;
}

std::optional<PdfNotes::Companion> PdfNotes::companion(const std::string& pdf) {
  for (int64_t id : store_.containing("#highlights")) {
    const auto note = store_.get(id);
    if (!note) continue;
    json doc = parse_content(note->content);
    if (!doc.contains("content") || !doc["content"].is_array()) continue;
    for (const auto& block : doc["content"])
      if (type_of(block) == "paragraph")
        if (const auto link = link_in(block, pdf); link && link->fragment == "highlights") return Companion{id, note->title, note->updated_at, std::move(doc)};
  }
  return std::nullopt;
}

PdfNotes::Companion PdfNotes::open_companion(const std::string& pdf, bool german) {
  if (auto c = companion(pdf)) return *std::move(c);
  std::string title = title_of_(pdf);
  if (title.size() > 900) title = pdf;
  json first = {{"type", "paragraph"}, {"content", json::array()}};
  first["content"].push_back({{"type", "text"}, {"text", "PDF: "}});
  first["content"].push_back(link_text(title, file_url(pdf) + "#highlights"));
  json doc = {{"type", "doc"}, {"content", json::array()}};
  doc["content"].push_back(first);

  // beside the note the PDF belongs to
  std::string folder;
  for (int64_t id : store_.containing(file_url(pdf))) {
    for (const auto& n : store_.list())
      if (n.id == id && n.path.find('/') != std::string::npos) folder = n.path.substr(0, n.path.rfind('/'));
    break;
  }
  const json note = service_.create_note(title + (german ? " – Markierungen" : " – Highlights"), doc.dump(), folder);
  return {note["id"].get<int64_t>(), note["title"].get<std::string>(), note["updated_at"].get<int64_t>(), doc};
}

void PdfNotes::save(const Companion& c) {
  SaveInfo info;
  info.base = c.updated_at;
  service_.update_note(c.id, c.title, c.doc.dump(), info);
}

json PdfNotes::list(const std::string& pdf) {
  if (!has_pdf_(pdf)) throw ServiceError(404, "PDF not found");
  json items = json::array();
  const auto c = companion(pdf);
  if (!c) return {{"note_id", 0}, {"title", title_of_(pdf)}, {"items", items}};
  const json& blocks = c->doc["content"];
  for (size_t i = 0; i < blocks.size(); ++i) {
    const auto m = read_mark(blocks[i], pdf);
    if (!m) continue;
    const size_t end = section_end(blocks, i, pdf);
    json section = json::array();
    for (size_t k = i + 1; k < end; ++k) section.push_back(blocks[k]);
    const bool comment = i + 1 < end && is_comment(blocks[i + 1], pdf);
    items.push_back({{"page", m->page}, {"selection", m->raw_selection}, {"color", m->color}, {"text", m->text},
                     {"comment", comment ? plain(blocks[i + 1]) : ""},
                     {"cards", extract_cards({{"type", "doc"}, {"content", section}}).size()}});
  }
  return {{"note_id", c->id}, {"title", title_of_(pdf)}, {"items", items}};
}

json PdfNotes::add(const json& body) {
  const std::string pdf = pdf_of(body);
  const bool german = text_field(body, "lang", 10) == "de";
  if (!body.contains("items") || !body["items"].is_array() || body["items"].empty() || body["items"].size() > kMaxItems) bad("items must be a list of highlights");
  std::vector<std::pair<Mark, std::string>> marks;
  for (const auto& j : body["items"]) {
    marks.emplace_back(mark_from(j), trimmed(text_field(j, "comment", kMaxText)));
    if (trimmed(marks.back().first.text).empty()) bad("a highlight needs its text");
  }
  std::lock_guard lock(mu_);
  Companion c = open_companion(pdf, german);
  if (c.doc["content"].size() + marks.size() > 4 * kMaxItems) bad("too many highlights");
  for (const auto& [m, comment] : marks) add_mark(c.doc["content"], pdf, m, comment, german);
  save(c);
  return list(pdf);
}

json PdfNotes::change(const json& body) {
  const std::string pdf = pdf_of(body);
  const Mark wanted = mark_from(body);
  std::lock_guard lock(mu_);
  auto c = companion(pdf);
  const auto at = c ? find_mark(c->doc["content"], pdf, wanted) : std::nullopt;
  if (!at) throw ServiceError(404, "highlight not found");
  json& blocks = c->doc["content"];
  if (body.contains("color")) {
    // only the address of the link: the quote may have been edited
    const std::string href = href_of(pdf, wanted);
    std::function<void(json&)> recolor = [&](json& n) {
      if (n.contains("marks") && n["marks"].is_array())
        for (auto& m : n["marks"])
          if (type_of(m) == "link" && link_in(n, pdf)) m["attrs"]["href"] = href;
      if (n.contains("content") && n["content"].is_array())
        for (auto& child : n["content"]) recolor(child);
    };
    recolor(blocks[*at]["content"].back());
  }
  if (body.contains("comment")) {
    const std::string comment = trimmed(text_field(body, "comment", kMaxText));
    if (*at + 1 < blocks.size() && is_comment(blocks[*at + 1], pdf)) blocks.erase(*at + 1);
    if (!comment.empty()) insert_at(blocks, *at + 1, paragraph(harmless(comment)));
  }
  save(*c);
  return list(pdf);
}

json PdfNotes::remove(const json& body) {
  const std::string pdf = pdf_of(body);
  const Mark wanted = mark_from(body);
  std::lock_guard lock(mu_);
  auto c = companion(pdf);
  const auto at = c ? find_mark(c->doc["content"], pdf, wanted) : std::nullopt;
  if (!at) throw ServiceError(404, "highlight not found");
  json& blocks = c->doc["content"];
  size_t end = section_end(blocks, *at, pdf);
  const Mark m = *read_mark(blocks[*at], pdf);
  const std::string label = plain(blocks[*at]["content"].back());
  if (*at + 1 < end && is_comment(blocks[*at + 1], pdf)) blocks.erase(*at + 1), --end;
  bool more = false;
  for (size_t i = *at + 1; i < end; ++i) more = more || has_cards(blocks[i]);
  blocks.erase(*at);
  if (more) {
    json line = {{"type", "paragraph"}, {"content", json::array()}};
    line["content"].push_back({{"type", "text"}, {"text", "PDF: "}});
    line["content"].push_back(link_text(label, href_of(pdf, m)));
    insert_at(blocks, *at, line);
  }
  save(*c);
  return list(pdf);
}

json PdfNotes::insert(const json& body) {
  const std::string pdf = pdf_of(body);
  const bool german = text_field(body, "lang", 10) == "de";
  const Mark m = mark_from(body);
  json cards = json::array();
  if (const std::string markdown = text_field(body, "cards", 100'000); !markdown.empty()) {
    const json doc = markdown_to_doc(markdown);
    if (extract_cards(doc).empty()) bad("no card in this text");
    cards = doc["content"];
  }
  if (!body.contains("note_id") || !body["note_id"].is_number_integer()) bad("note_id must be a number");
  const auto id = body["note_id"].get<int64_t>();
  if (trimmed(m.text).empty()) bad("a highlight needs its text");

  std::lock_guard lock(mu_);
  if (id == 0) {
    Companion c = open_companion(pdf, german);
    json& blocks = c.doc["content"];
    const size_t at = add_mark(blocks, pdf, m, "", german);
    size_t end = section_end(blocks, at, pdf);
    for (auto& card : cards) insert_at(blocks, end++, card);
    save(c);
    return {{"note_id", c.id}};
  }
  const auto note = store_.get(id);
  if (!note) throw ServiceError(404, "note not found");
  Companion c{id, note->title, note->updated_at, parse_content(note->content)};
  json& blocks = c.doc["content"];
  if (!blocks.is_array()) blocks = json::array();
  while (!blocks.empty() && type_of(blocks.back()) == "paragraph" && !blocks.back().contains("content")) blocks.erase(blocks.size() - 1);
  const std::string label = title_of_(pdf) + (german ? ", Seite " : ", page ") + std::to_string(m.page);
  for (auto& card : cards) blocks.push_back(card);
  blocks.push_back(cards.empty() ? quote(pdf, m, label) : source_line(pdf, m, label, german));
  save(c);
  return {{"note_id", id}};
}
