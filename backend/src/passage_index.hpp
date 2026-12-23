#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "db.hpp"
#include "note_store.hpp"
#include "passages.hpp"
#include "semantic_index.hpp"

// Finds the passages of notes and PDFs that answer a question: full-text search and, with a
// model, embeddings of every passage, merged by rank.
//
// It lives in its own database file next to the notes' one ("synapse.sources.db"): everything in
// it can be computed again, and writing vectors never makes saving a note wait. A background
// thread keeps it up to date; only passages whose text changed are embedded again.
class PassageIndex {
 public:
  // `attachments` is the folder with the vault's PDFs.
  PassageIndex(NoteStore& store, SemanticIndex& semantic, const std::string& db_path, std::filesystem::path attachments,
               ImageText image_text = {});
  ~PassageIndex();

  void note_changed(int64_t id);
  void note_removed(int64_t id);

  struct Hit {
    int64_t note_id = 0;  // 0 = from a PDF
    std::string pdf;      // file name in the attachments folder
    std::string title;
    Passage passage;
    double score = 0;       // only good for comparing hits of one search
    float similarity = 0;   // cosine to the question, 0 without a model
    float coverage = 0;     // share of the question's words found in the passage
    bool weak = false;      // hardly shares words or meaning with the question; maybe nothing here answers it
  };
  // Empty optional = everything.
  struct Scope {
    std::set<int64_t> notes;
    std::set<std::string> pdfs;
  };
  enum class Mode { hybrid, text, semantic };
  // `context` is what was asked before; it counts half, so "and why?" still finds the topic.
  std::vector<Hit> search(const std::string& question, const std::string& context, const std::optional<Scope>& scope, size_t limit,
                          Mode mode = Mode::hybrid);

  struct Pdf {
    std::string name, title, version, status;  // status: new (text not read yet) | ok | empty (scanned) | unreadable
    int pages = 0, empty_pages = 0;
    std::vector<int64_t> notes;  // that link to it
  };
  std::vector<Pdf> pdfs();
  // The text of each page, read by the browser. Empty `pages` = could not be opened.
  // False if there is no such PDF or it has changed since `version`.
  bool set_pdf_text(const std::string& name, const std::string& version, const std::string& title, const std::vector<std::string>& pages);

  // All passages of a PDF, in order. Empty if it is not there or its text is not known.
  std::vector<Passage> pdf_passages(const std::string& name);
  // The text of one page of a scan, recognised later. False if the PDF or its other pages are not known.
  bool set_page_text(const std::string& name, int page, const std::string& text);
  // Forgets that the text of these PDFs was read, so that it is read again.
  void read_again(const std::vector<std::string>& names);
  // A scan often still has a page number or a stamp as text; that does not count.
  static bool has_text(const std::string& page);

  struct Progress {
    size_t notes = 0;     // waiting to be split
    size_t passages = 0;  // waiting to be embedded
  };
  Progress pending();

  // Why two notes are similar: the passage of each that is closest to one of the other. Nothing if they are not indexed yet.
  std::optional<std::pair<Passage, Passage>> closest(int64_t note, int64_t other);

 private:
  // Vectors are kept as bytes: a quarter of the memory, and the ranking stays the same.
  struct Vec {
    int64_t passage;
    float norm;
    std::vector<int8_t> v;
  };

  void open(const std::string& path);
  void worker();
  void sync_notes();
  void sync_pdfs();  // needs mu_
  void index_note(int64_t id);
  // Replaces the passages of a source, keeping the vectors of those that stay the same. Needs mu_ and a transaction.
  void store_passages(int64_t source, const std::string& title, const std::vector<Passage>& passages);
  void remove_source(int64_t source);  // needs mu_
  void load_vectors(int64_t source = 0);  // needs mu_
  void load_model(const std::string& model);
  bool embed_next();
  void tell_semantic(int64_t source);  // needs mu_

  NoteStore& store_;
  SemanticIndex& semantic_;
  std::filesystem::path attachments_;
  ImageText image_text_;

  std::mutex mu_;  // database and vectors
  std::unique_ptr<Db> db_;
  std::string model_;  // whose vectors are loaded
  std::unordered_map<int64_t, std::vector<Vec>> vectors_;  // by source
  std::deque<int64_t> to_embed_;                           // passages, next first
  int64_t pdfs_checked_ = 0;

  std::atomic<int> searching_{0};  // the worker lets searches go first
  std::mutex queue_mu_;
  std::condition_variable queue_cv_;
  std::map<int64_t, int64_t> queue_;  // note id -> earliest processing time (ms)
  bool synced_ = false;               // the first comparison with the notes is done
  bool stop_ = false;
  std::thread thread_;
};
