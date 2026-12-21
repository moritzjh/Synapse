#pragma once

#include <json.hpp>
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

std::vector<Passage> split_note(const nlohmann::json& doc);
std::vector<Passage> split_page(const std::string& text, int page);

// PDFs a note links to: (file name in the attachments folder, link text).
std::vector<std::pair<std::string, std::string>> linked_pdfs(const nlohmann::json& doc);

// The words of a question that are worth searching for: lower case, no filler words.
std::vector<std::string> query_terms(const std::string& question);
// The part of a term that inflected forms share ("mitochondrien" → "mitochondri"). The term itself if short.
std::string term_stem(const std::string& term);
// Lower case (ASCII and umlauts), for comparing terms with text.
std::string fold_case(std::string s);
