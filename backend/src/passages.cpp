#include "passages.hpp"

#include <algorithm>
#include <cctype>
#include <set>

#include "content.hpp"
#include "explain.hpp"

using json = nlohmann::json;

namespace {

// Bytes, not characters: about 100 to 200 words, well inside the 512 tokens the models read.
constexpr size_t kTarget = 900;
constexpr size_t kMax = 1400;
constexpr size_t kMinBeforeCut = 250;  // a passage shorter than this rather grows past the target
constexpr size_t kAnchor = 90;

std::string trim(const std::string& s) {
  const char* ws = " \t\n\r";
  const size_t b = s.find_first_not_of(ws);
  return b == std::string::npos ? "" : s.substr(b, s.find_last_not_of(ws) - b + 1);
}

// At most `n` bytes, never cutting a character in half.
size_t char_boundary(const std::string& s, size_t n) {
  if (n >= s.size()) return s.size();
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
  return n;
}

std::string attr(const json& node, const char* key) {
  const auto a = node.find("attrs");
  if (a == node.end() || !a->is_object()) return "";
  const auto v = a->find(key);
  return v != a->end() && v->is_string() ? v->get<std::string>() : "";
}

std::string type_of(const json& node) {
  const auto t = node.is_object() ? node.find("type") : node.end();
  return node.is_object() && t != node.end() && t->is_string() ? t->get<std::string>() : "";
}

const json& children(const json& node) {
  static const json none = json::array();
  const auto c = node.is_object() ? node.find("content") : node.end();
  return node.is_object() && c != node.end() && c->is_array() ? *c : none;
}

std::string inline_text(const json& node) {
  std::string out;
  for (const auto& c : children(node)) {
    const std::string t = type_of(c);
    if (t == "text") out += c.value("text", "");
    else if (t == "hardBreak") out += '\n';
    else if (t == "inlineMath") out += "$" + attr(c, "latex") + "$";
    else out += inline_text(c);
  }
  return out;
}

bool is_list(const std::string& t) { return t == "bulletList" || t == "orderedList" || t == "taskList"; }

void add_line(std::string& out, const std::string& line) {
  if (line.empty()) return;
  if (!out.empty()) out += '\n';
  out += line;
}

// A block as readable lines. Lists keep their bullets, table rows become "a | b".
std::string block_text(const json& node, int indent = 0) {
  const std::string t = type_of(node);
  if (t == "paragraph" || t == "heading" || t == "detailsSummary") return strip_syntax(inline_text(node));
  if (t == "codeBlock") return trim(inline_text(node));
  if (t == "image") return attr(node, "alt");
  if (t == "mermaid") return attr(node, "code");
  if (t == "blockMath") return "$$" + attr(node, "latex") + "$$";
  if (t == "pageLink") return attr(node, "title");
  if (t == "database") return node.contains("attrs") ? trim(database_text(node["attrs"])) : "";
  std::string out;
  if (is_list(t)) {
    int n = 0;
    for (const auto& item : children(node)) {
      const std::string mark = t == "orderedList" ? std::to_string(++n) + ". " : "- ";
      std::string text;
      for (const auto& part : children(item)) add_line(text, block_text(part, indent + 1));
      if (!text.empty()) add_line(out, std::string(static_cast<size_t>(indent) * 2, ' ') + mark + text);
    }
    return out;
  }
  if (t == "tableRow") {
    for (const auto& cell : children(node)) {
      std::string text;
      for (const auto& part : children(cell)) add_line(text, block_text(part));
      std::replace(text.begin(), text.end(), '\n', ' ');
      out += (out.empty() ? "" : " | ") + text;
    }
    return out;
  }
  for (const auto& c : children(node)) add_line(out, block_text(c, indent));
  return out;
}

// How the block starts in the editor (raw syntax, up to the first line break).
std::string first_line(const json& node) {
  const std::string t = type_of(node);
  if (t == "paragraph" || t == "heading" || t == "codeBlock" || t == "detailsSummary") {
    const std::string s = trim(inline_text(node));
    return s.substr(0, s.find('\n'));
  }
  for (const auto& c : children(node))
    if (std::string s = first_line(c); !s.empty()) return s;
  return "";
}

// Pieces of at most kMax bytes, cut at a line, sentence or word end.
std::vector<std::string> split_long(const std::string& text) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (text.size() - pos > kMax) {
    const size_t lo = pos + kTarget / 2, hi = pos + char_boundary(text.substr(pos, kMax + 4), kTarget);
    size_t cut = std::string::npos;
    for (const char* end : {"\n", ". ", "; ", " "}) {
      const size_t p = text.rfind(end, hi);
      if (p != std::string::npos && p >= lo) {
        cut = p + 1;
        break;
      }
    }
    if (cut == std::string::npos) cut = hi;
    out.push_back(trim(text.substr(pos, cut - pos)));
    pos = cut;
  }
  out.push_back(trim(text.substr(pos)));
  std::erase_if(out, [](const std::string& s) { return s.empty(); });
  return out;
}

class Splitter {
 public:
  explicit Splitter(const ImageText& image_text) : image_text_(image_text) {}

  void walk(const json& nodes) {
    for (const auto& n : nodes) {
      const std::string t = type_of(n);
      if (t == "heading") {
        heading(n);
      } else if (t == "callout" || t == "blockquote" || t == "details" || t == "detailsContent") {
        walk(children(n));
      } else {
        const std::string raw = t == "paragraph" ? trim(inline_text(n)) : "";
        block(block_text(n), first_line(n));
        open_question_ = raw.size() >= 2 && raw.compare(raw.size() - 2, 2, ">>") == 0;
        if (t == "image" && image_text_) {
          const std::string src = attr(n, "src");
          if (const std::string text = trim(image_text_(src)); !text.empty()) {
            flush();
            cur_ = {"", "", src, text};
            flush();
          }
        }
      }
    }
  }

  std::vector<Passage> finish() {
    flush();
    return std::move(out_);
  }

 private:
  void heading(const json& n) {
    flush();
    const auto a = n.find("attrs");
    int level = a != n.end() && a->is_object() && a->contains("level") && (*a)["level"].is_number_integer() ? (*a)["level"].get<int>() : 1;
    std::string text = strip_syntax(inline_text(n));
    std::replace(text.begin(), text.end(), '\n', ' ');
    while (!above_.empty() && above_.back().first >= level) above_.pop_back();
    if (!text.empty()) above_.emplace_back(level, text.substr(0, char_boundary(text, 200)));
    open_question_ = false;
  }

  void block(const std::string& text, const std::string& starts_with) {
    if (text.empty()) return;
    // a question and the list with its answers belong together
    if (cur_.text.size() >= kMinBeforeCut && cur_.text.size() + text.size() > kTarget && !open_question_) flush();
    if (cur_.anchor.empty()) cur_.anchor = starts_with.substr(0, char_boundary(starts_with, kAnchor));
    add_line(cur_.text, text);
    if (cur_.text.size() > kMax) flush();
  }

  void flush() {
    if (!cur_.text.empty()) {
      if (!above_.empty()) cur_.heading = above_.back().second;
      for (const auto& [_, h] : above_) cur_.path += (cur_.path.empty() ? "" : " › ") + h;
      auto parts = split_long(cur_.text);
      for (size_t i = 0; i < parts.size(); ++i) {
        Passage p = cur_;
        if (i > 0 && p.anchor.rfind("/uploads/", 0) != 0) p.anchor = parts[i].substr(0, char_boundary(parts[i], std::min(kAnchor, parts[i].find('\n'))));
        p.text = std::move(parts[i]);
        out_.push_back(std::move(p));
      }
    }
    cur_ = {};
  }

  const ImageText& image_text_;
  std::vector<std::pair<int, std::string>> above_;  // (level, heading)
  Passage cur_;
  bool open_question_ = false;
  std::vector<Passage> out_;
};

std::string percent_decode(const std::string& s) {
  auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
      out += static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2]));
      i += 2;
    } else out += s[i];
  }
  return out;
}

void collect_pdfs(const json& node, std::vector<std::pair<std::string, std::string>>& out) {
  if (type_of(node) == "text" && node.contains("marks") && node["marks"].is_array())
    for (const auto& m : node["marks"])
      if (type_of(m) == "link")
        if (const auto link = parse_file_link(attr(m, "href")); link && fold_case(link->name).ends_with(".pdf")) {
          // "Seite 5" on a link to a highlight is not what the PDF is called
          const bool to_place = link->fragment.find("selection=") != std::string::npos;
          out.emplace_back(link->name, to_place ? "" : node.value("text", ""));
        }
  for (const auto& c : children(node)) collect_pdfs(c, out);
}

void replace_all(std::string& s, const std::string& from, const std::string& to) {
  for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
}

// Question words, articles and the like: they are in every note and say nothing about the topic.
const std::set<std::string>& filler_words() {
  static const std::set<std::string> s = {
      // German
      "aber", "alle", "alles", "als", "also", "am", "an", "auch", "auf", "aus", "bei", "beim", "bin", "bis", "bitte", "da", "damit",
      "dann", "das", "dass", "dem", "den", "denn", "der", "des", "die", "dies", "diese", "diesem", "diesen", "dieser", "dieses", "doch",
      "du", "durch", "ein", "eine", "einem", "einen", "einer", "eines", "er", "erklär", "erkläre", "es", "etwas", "für", "gab", "genau",
      "gibt", "hab", "habe", "haben", "hat", "hatte", "ich", "ihr", "im", "in", "ist", "ja", "kann", "kannst", "kein", "keine", "können",
      "mach", "macht", "machen", "man", "mein", "meine", "meinen", "mir", "mit", "nach", "nicht", "noch", "nur", "ob", "oder", "sein",
      "seine", "sich", "sie", "sind", "so", "steht", "über", "um", "und", "uns", "unter", "vom", "von", "vor", "wann", "war", "waren",
      "warum", "was", "welche", "welchem", "welchen", "welcher", "welches", "wem", "wen", "wenn", "wer", "werden", "weshalb", "wie",
      "wieso", "wieviel", "wird", "wo", "wodurch", "wofür", "woher", "wohin", "womit", "worin", "wozu", "wurde", "wurden", "zu", "zum",
      "zur", "zwischen", "notiz", "notizen",
      // English
      "about", "all", "and", "any", "are", "as", "at", "be", "been", "by", "can", "could", "did", "do", "does", "explain", "for", "from",
      "had", "has", "have", "how", "if", "into", "is", "it", "its", "just", "me", "my", "no", "not", "of", "on", "or", "please", "say",
      "should", "some", "tell", "than", "that", "the", "their", "them", "then", "there", "these", "they", "this", "to", "was", "we",
      "were", "what", "when", "where", "which", "while", "who", "whom", "whose", "why", "will", "with", "would", "you", "your", "note",
      "notes",
  };
  return s;
}

}  // namespace

std::string fold_case(std::string s) {
  for (auto& c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  replace_all(s, "Ä", "ä");
  replace_all(s, "Ö", "ö");
  replace_all(s, "Ü", "ü");
  return s;
}

std::optional<FileLink> parse_file_link(const std::string& href) {
  for (const std::string prefix : {"/uploads/", "attachments/"}) {
    if (href.rfind(prefix, 0) != 0) continue;
    const size_t hash = href.find('#');
    FileLink link{percent_decode(href.substr(prefix.size(), hash == std::string::npos ? hash : hash - prefix.size())), hash == std::string::npos ? "" : href.substr(hash + 1)};
    if (link.name.empty() || link.name[0] == '.' || link.name.find_first_of(std::string("/\\\0", 3)) != std::string::npos) return std::nullopt;
    return link;
  }
  return std::nullopt;
}

std::string file_url(const std::string& name) {
  static const char* hex = "0123456789ABCDEF";
  std::string out = "/uploads/";
  for (unsigned char c : name) {
    if (c < 0x80 && (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')) out += static_cast<char>(c);
    else out += {'%', hex[c >> 4], hex[c & 15]};
  }
  return out;
}

std::vector<Passage> split_note(const json& doc, const ImageText& image_text) {
  Splitter s(image_text);
  s.walk(children(doc));
  return s.finish();
}

std::vector<Passage> split_page(const std::string& text, int page) {
  std::vector<Passage> out;
  std::string cur;
  auto flush = [&] {
    for (auto& part : split_long(cur)) {
      Passage p;
      p.anchor = part.substr(0, char_boundary(part, std::min(kAnchor, part.find('\n'))));
      p.text = std::move(part);
      p.page = page;
      out.push_back(std::move(p));
    }
    cur.clear();
  };
  for (size_t pos = 0; pos <= text.size();) {
    const size_t end = std::min(text.find('\n', pos), text.size());
    const std::string line = trim(text.substr(pos, end - pos));
    if (cur.size() >= kMinBeforeCut && cur.size() + line.size() > kTarget) flush();
    add_line(cur, line);
    pos = end + 1;
  }
  flush();
  return out;
}

std::vector<std::pair<std::string, std::string>> linked_pdfs(const json& doc) {
  std::vector<std::pair<std::string, std::string>> out;
  collect_pdfs(doc, out);
  return out;
}

std::vector<std::string> query_terms(const std::string& question) {
  constexpr size_t kMaxTerms = 24;
  std::vector<std::string> terms, filler;
  const std::string s = fold_case(question) + ' ';
  std::string word;
  auto done = [&] {
    if (word.empty()) return;
    const bool useful = word.size() > 1 && !filler_words().count(word);
    auto& to = useful ? terms : filler;
    if (std::find(to.begin(), to.end(), word) == to.end()) to.push_back(word);
    word.clear();
  };
  for (size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    // „“”‘’–—… (U+2000–U+206F) and «»·¿° (U+00A0–U+00BF) separate words like ASCII punctuation
    if (c == 0xE2 && i + 2 < s.size() && (static_cast<unsigned char>(s[i + 1]) == 0x80 || static_cast<unsigned char>(s[i + 1]) == 0x81)) {
      done();
      i += 2;
    } else if (c == 0xC2 && i + 1 < s.size()) {
      done();
      i += 1;
    } else if (c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')) {
      word += s[i];
    } else {
      done();
    }
  }
  if (terms.empty()) terms = filler;  // "Wer war das?" – better than nothing
  if (terms.size() > kMaxTerms) terms.resize(kMaxTerms);
  return terms;
}

std::string term_stem(const std::string& term) {
  if (term.size() >= 7) return term.substr(0, char_boundary(term, term.size() - 2));
  if (term.size() >= 5 && std::string("sne").find(term.back()) != std::string::npos) return term.substr(0, term.size() - 1);
  return term;
}
