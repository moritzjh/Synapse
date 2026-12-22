#pragma once

#include <functional>
#include <json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Cuts notes and PDF pages into passages: pieces of about a paragraph to half a page that
// can be found, quoted and jumped to on their own.
struct Passage {
  std::string heading;  // nearest heading above, "" at the top
  std::string path;     // all headings above, "Zelle › Kern"
  std::string anchor;   // how the first block starts, as it is written in the note. The editor finds the
                        // place by this text, so it also works after edits elsewhere in the note.
  std::string text;     // readable text without card and link syntax, one line per block
  int page = 0;         // PDFs: 1-based page
};

// `image_text` gives the text recognised in a picture, "" if none. It becomes a passage of its own whose anchor is the picture's address.
using ImageText = std::function<std::string(const std::string& src)>;
std::vector<Passage> split_note(const nlohmann::json& doc, const ImageText& image_text = {});
std::vector<Passage> split_page(const std::string& text, int page);

// PDFs a note links to: (file name in the attachments folder, link text).
std::vector<std::pair<std::string, std::string>> linked_pdfs(const nlohmann::json& doc);

// "/uploads/a%20b.pdf#page=3" → {"a b.pdf", "page=3"}; also with "attachments/". Nothing for any other address.
struct FileLink {
  std::string name, fragment;
};
std::optional<FileLink> parse_file_link(const std::string& href);
// The address of a file in the attachments folder: "/uploads/a%20b.pdf"
std::string file_url(const std::string& name);

// The words of a question that are worth searching for: lower case, no filler words.
std::vector<std::string> query_terms(const std::string& question);
// The part of a term that inflected forms share ("mitochondrien" → "mitochondri"). The term itself if short.
std::string term_stem(const std::string& term);
// Lower case (ASCII and umlauts), for comparing terms with text.
std::string fold_case(std::string s);
