#pragma once

#include <json.hpp>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "ask.hpp"
#include "db.hpp"
#include "passage_index.hpp"
#include "service.hpp"

// "AI wiki" mode: from sources the user picks, their AI proposes linked pages in one folder.
//
// The requests to the AI are made by the page (frontend/src/wiki) through /api/ai/chat. This side hands out
// the text of the sources, keeps the unfinished work so that it survives a closed window, and writes a
// page only when the user accepted it. It remembers the text it wrote, so a page that was edited by hand
// can be told apart, and refuses to overwrite a page that has changed since the user looked at it.
class Wiki {
 public:
  Wiki(NoteStore& store, PassageIndex& passages, Service& svc, Ask& ask, const std::string& db_path);

  nlohmann::json list();                                       // [{id, title, folder, pages, unfinished}]
  nlohmann::json create(const nlohmann::json& body);           // {title, folder, scope}
  nlohmann::json get(int64_t id);                              // … with scope, state, run, rev, pages
  nlohmann::json update(int64_t id, const nlohmann::json& body);  // {title?, scope?}
  void remove(int64_t id);                                     // forgets the wiki, its pages stay as notes

  // What the wiki is made from: [{key, kind, title, folder, chars, hash, status}], without its own pages
  nlohmann::json sources(int64_t id);
  nlohmann::json source_text(int64_t id, const nlohmann::json& body);  // {key} → {hash, title, passages}

  // Unfinished work, kept as it is: {rev, run, state?} → {rev}. A stale `rev` (another window) is refused.
  nlohmann::json save_run(int64_t id, const nlohmann::json& body);
  // {key, title, markdown, seen}: `seen` is the updated_at of the page the user compared with, 0 = a new page
  nlohmann::json apply(int64_t id, const nlohmann::json& body);
  nlohmann::json drop_page(int64_t id, const nlohmann::json& body);  // {key, seen}: into the trash

  void follow_folder(const std::string& from, const std::string& to);
  void follow_uid(const std::string& from, const std::string& to);  // device sync made one note of two

 private:
  struct Source {
    std::string key, title, folder, status = "ok";
    int64_t note = 0;
    std::string pdf;
  };
  struct Measure {
    int64_t version = 0;
    size_t chars = 0;
    std::string hash;
  };
  nlohmann::json row(int64_t id);  // needs mu_
  std::vector<Source> resolve(int64_t id);
  std::vector<Passage> passages_of(const Source& s);
  std::unordered_map<std::string, int64_t> notes_by_uid();

  NoteStore& store_;
  PassageIndex& passages_;
  Service& svc_;
  Ask& ask_;
  std::mutex mu_;        // db_
  std::mutex apply_mu_;  // one page at a time
  std::mutex measure_mu_;
  std::unordered_map<int64_t, Measure> measured_;  // by note
  std::unique_ptr<Db> db_;
};
