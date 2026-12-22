#pragma once

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <json.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "db.hpp"
#include "note_store.hpp"
#include "ocr.hpp"

// Text recognition for scanned PDF pages and for pictures in notes. The networks (27 MB) are downloaded
// on request; everything after that happens on this computer.
//
// The browser draws a page and sends its pixels, one page at a time: it can show PDFs already, and it
// can stop and go on at any page. Results are kept in "synapse.ocr.db", by the content of the file, so
// renaming or moving a file does not lose them.
class Scans {
 public:
  Scans(NoteStore& store, const std::string& db_path, std::filesystem::path attachments, std::filesystem::path model_dir);
  ~Scans();

  // {installed, size, download: {running, done, total, error}}
  nlohmann::json status();
  void download();
  void cancel_download();
  void remove();
  bool installed() const;

  // What is still to be read: [{name, url, kind: "pdf" | "image", pages: [numbers]}]; pictures have page 0.
  nlohmann::json pending();
  // {state: "none" | "ok" | "empty", lines: [{t, q: [8 corners], w: [[from, to, x0, x1]]}]}, places as fractions of the page
  nlohmann::json page(const std::string& name, int page);
  // Reads one page: `gray` holds a byte per pixel. Known pages are answered from the database. `stop` is asked now and then.
  nlohmann::json read(const std::string& name, int page, const std::string& gray, int width, int height, const std::function<bool()>& stop);
  // There is nothing to read on this page (a picture that is only a few pixels large).
  nlohmann::json skip(const std::string& name, int page);

  // Recognised text for the search, "" if there is none.
  std::string page_text(const std::string& name, int page);
  std::string image_text(const std::string& src);
  // Which pages of a PDF have no text of their own.
  void set_pages_without_text(const std::string& name, const std::vector<int>& pages);
  bool knows(const std::string& name);

  // Called after a page has been read and had text.
  std::function<void(const std::string& name, int page, const std::string& text)> on_text;

 private:
  struct Result {
    std::string text, lines;
  };
  // Path of a PDF or picture in the attachments folder. ServiceError 404 for everything else.
  std::filesystem::path file(const std::string& name) const;
  std::string content_id(const std::string& name);  // SHA-256 of the file, "" if it is gone
  std::optional<Result> find(const std::string& name, int page);
  nlohmann::json store(const std::string& name, int page, const std::vector<Ocr::Line>& lines, int width, int height);
  void run_download();

  NoteStore& store_;
  std::filesystem::path attachments_, dir_;

  std::mutex mu_;  // database
  std::unique_ptr<Db> db_;

  std::mutex reading_;  // one page at a time
  std::unique_ptr<Ocr> ocr_;

  std::mutex job_mu_;
  std::thread job_;
  bool job_running_ = false;
  std::string job_error_;
  std::atomic<uint64_t> job_done_{0};
  std::atomic<bool> job_cancel_{false};
};
