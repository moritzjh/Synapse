#pragma once

#include <functional>
#include <json.hpp>
#include <mutex>
#include <string>

#include "service.hpp"

// Highlights in PDFs. They belong to the user, so they are kept in an ordinary note beside the other
// notes ("Skript – Markierungen"), never in the PDF and never only in a database:
//
//   PDF: [Skript](attachments/skript.pdf#highlights)
//
//   > The marked text
//   >
//   > [Seite 5](attachments/skript.pdf#page=5&selection=12,0,14,20&color=yellow)
//
//   A comment, and flashcards about it
//
// The note is all there is: what is changed in it (here, in Obsidian, anywhere) changes the highlights.
// `selection` is the place in the text of the page, "first item, character, last item, character";
// Obsidian understands these links too.
class PdfNotes {
 public:
  // `has_pdf` tells whether such a file exists, `title_of` what it is called.
  PdfNotes(NoteStore& store, Service& service, std::function<bool(const std::string&)> has_pdf, std::function<std::string(const std::string&)> title_of)
      : store_(store), service_(service), has_pdf_(std::move(has_pdf)), title_of_(std::move(title_of)) {}

  // {note_id (0 = no highlights yet), title, items: [{page, selection, color, text, comment, cards}]}
  nlohmann::json list(const std::string& pdf);
  // {pdf, lang, items: [{page, selection, text, color?, comment?}]}; those that are there already stay as they are
  nlohmann::json add(const nlohmann::json& body);
  // {pdf, page, selection, color?, comment?}
  nlohmann::json change(const nlohmann::json& body);
  // {pdf, page, selection}. Cards about it stay, with a link to the page.
  nlohmann::json remove(const nlohmann::json& body);
  // Puts cards or a quote into a note: {pdf, lang, note_id, page, selection, text, color?, cards?: Markdown}.
  // note_id 0 = below the highlight in the PDF's own note. Returns {note_id}.
  nlohmann::json insert(const nlohmann::json& body);

 private:
  struct Place {
    int page;
    std::string selection;
  };
  struct Companion {
    int64_t id = 0;
    std::string title;
    int64_t updated_at = 0;
    nlohmann::json doc;
  };
  std::string pdf_of(const nlohmann::json& body) const;
  std::optional<Companion> companion(const std::string& pdf);
  Companion open_companion(const std::string& pdf, bool german);
  void save(const Companion& c);

  NoteStore& store_;
  Service& service_;
  std::function<bool(const std::string&)> has_pdf_;
  std::function<std::string(const std::string&)> title_of_;
  std::mutex mu_;
};
