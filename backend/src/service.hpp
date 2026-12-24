#pragma once

#include <functional>
#include <json.hpp>
#include <mutex>
#include <stdexcept>
#include <string>

#include "note_store.hpp"
#include "semantic_index.hpp"
#include "vault.hpp"

// Error with an HTTP-style status, reported as JSON by the HTTP API and as a
// tool error by the MCP server.
struct ServiceError : std::runtime_error {
  ServiceError(int status, const std::string& msg) : std::runtime_error(msg), status(status) {}
  int status;
};

// Everything the app can do, in one place. The REST API (main.cpp) and the
// MCP server (mcp.cpp) are thin adapters over these methods, and every
// change to a note is propagated to the vault and the semantic index here.
class Service {
 public:
  Service(NoteStore& store, SemanticIndex& semantic, Vault& vault) : store_(store), semantic_(semantic), vault_(vault) {}

  // Learning settings (changed at runtime from the settings page).
  struct StudyOptions {
    int new_cards_per_day = 20;
    double desired_retention = 0.9;  // recall probability FSRS aims for when scheduling
  };
  void set_study_options(const StudyOptions& o);
  StudyOptions study_options();

  // Folders with a special meaning (note_templates.cpp). Empty = not chosen yet.
  struct NoteOptions {
    std::string daily_folder;
    std::string daily_template;   // "Vorlagen/Tagesnotiz.md"
    std::string template_folder;
  };
  NoteOptions note_options();
  void set_note_options(NoteOptions o);  // cleans the names and calls on_note_options
  std::function<void(const NoteOptions&)> on_note_options;  // saves them
  // Opens the note of a day ("2026-12-21") or creates it: {id, created}. `lang` names the folder the first time.
  // `time` ("14:05") is for the {{time}} of its template.
  nlohmann::json open_daily(const std::string& date, const std::string& time, const std::string& lang);
  std::vector<std::string> template_folders();
  // Content of a template with its placeholders filled in: {doc}. `now` = "2026-12-21T14:05", the time where the user is.
  nlohmann::json render_template(int64_t id, const std::string& title, const std::string& now, const std::string& lang);

  // notes
  nlohmann::json list_notes();
  nlohmann::json get_note(int64_t id);                  // TipTap JSON content
  std::string note_markdown(int64_t id);                // body as Markdown
  int64_t find_note(const std::string& title);          // 0 if none
  // `uid`: the id the note was given where it was written (offline.hpp); empty = a new one
  nlohmann::json create_note(const std::string& title, const std::string& content, const std::string& folder = "", const std::string& uid = "");
  nlohmann::json create_note_markdown(const std::string& title, const std::string& markdown, const std::string& folder = "");
  nlohmann::json update_note(int64_t id, const std::string& title, const std::string& content, const SaveInfo& info = {});
  // The same for an editor: if somebody else changed the note since `info.base`, both changes are merged. The answer
  // then has merged = true and `base`, the number of the text that was sent, for whoever goes on typing in it. Or it has
  // replaced = true: what the other one wrote is only in the history. Or {deleted: key}: it is in the trash, with this text.
  nlohmann::json save_note(int64_t id, const std::string& title, const std::string& content, const SaveInfo& info);
  nlohmann::json update_note_markdown(int64_t id, const std::string& title, const std::string& markdown, const SaveInfo& info = {});
  void delete_note(int64_t id);

  // earlier versions and trash (service_history.cpp)
  nlohmann::json versions(int64_t id);                   // newest first: [{id, at, reason, title, size}]
  nlohmann::json version(int64_t id, int64_t version);   // … with its content (TipTap JSON)
  nlohmann::json restore_version(int64_t id, int64_t version);  // the note, plus `undo`: the version before it
  void keep_version(int64_t id, const std::string& reason);     // before something else changes the note
  nlohmann::json trash();                                // [{key, title, folder, batch, batch_name, at}]
  nlohmann::json trash_item(const std::string& key);     // … with its content
  nlohmann::json restore_trash(const nlohmann::json& keys);     // {restored: [note ids], failed}
  int purge_trash(const nlohmann::json& keys);           // for good; "all" or a list of keys

  // folders & subpages
  nlohmann::json tree();  // {folders: [...], folder_meta: {path: {color, icon}}, notes: [{id, title, path}]}
  nlohmann::json move_note(int64_t id, const std::string& folder);
  nlohmann::json create_subpage(int64_t parent_id, const std::string& title, const std::string& content);
  std::string create_folder(const std::string& path);
  void rename_folder(const std::string& from, const std::string& to);
  void delete_folder(const std::string& path);
  std::function<void(const std::string& from, const std::string& to)> on_folder_moved;  // renamed or moved in the app
  void set_folder_meta(const std::string& path, const std::string& color, const std::string& icon);

  // database blocks inside a note (Notion-style tables/boards)
  nlohmann::json databases(int64_t note_id);
  // values: {"Property name": value}; select options are matched by name and
  // created when missing. row_id empty = add a new row.
  nlohmann::json upsert_database_row(int64_t note_id, const std::string& db_id, const std::string& row_id,
                                     const nlohmann::json& values);

  nlohmann::json backlinks(int64_t id);
  // `linked`: also notes that are linked to this one, by a [[link]] in either direction
  nlohmann::json similar(int64_t id, size_t k = 8, bool linked = true);
  // Notes the user does not find similar to this one: [{id, title}]
  nlohmann::json unlike(int64_t id);
  void set_unlike(int64_t id, int64_t other, bool active);
  nlohmann::json related(int64_t id);  // links + backlinks + similar
  nlohmann::json search(const std::string& q);
  nlohmann::json semantic_search(const std::string& q, size_t k = 10);
  nlohmann::json graph();

  // flashcards
  nlohmann::json note_cards(int64_t note_id);
  nlohmann::json review_queue(const CardScope& scope, int limit = 100, bool refs = false, bool ahead = false);  // refs: see card_ref
  // Everything that is due until then, for a device that will be without a connection. `days` of new cards.
  nlohmann::json cards_ahead(int64_t until, int days, int limit);
  nlohmann::json review_stats(const CardScope& scope);
  nlohmann::json review_card(int64_t card_id, int rating, const std::string& ref = "");  // ref: must still be this card
  nlohmann::json import_progress(const nlohmann::json& body);  // {cards: [{id, state, stability, …}]}
  // [{note_id, cards, new, due, retention}] for every note with cards – the "knowledge map".
  // `at_ms` = 0 means now; a later time forecasts, optionally assuming `study_minutes` of studying per day.
  nlohmann::json mastery(int64_t at_ms = 0, int study_minutes = 0);
  // Pairs of cards that are easy to mix up: similar in meaning, different answers.
  // {enabled, pending (cards not embedded yet), pairs: [{a: card, b: card, similarity}]}
  nlohmann::json confusables(const CardScope& scope, size_t limit = 12);
  // "Explain it": compares what the user wrote from memory with the note. Empty text = just the outline
  // ({passages: n, headings: [...], previous}); otherwise {score, passages: [{heading, text, status, missing_terms}], previous}.
  nlohmann::json explain(int64_t note_id, const std::string& explanation);

  // exams
  nlohmann::json list_exams();
  nlohmann::json get_exam(int64_t id);
  nlohmann::json create_exam(const nlohmann::json& body);
  nlohmann::json update_exam(int64_t id, const nlohmann::json& body);
  void delete_exam(int64_t id);

  // mock exams (mock_exam.cpp)
  nlohmann::json list_mock_tests(int64_t exam_id);  // {available: questions, tests: [...]}
  nlohmann::json start_mock_test(int64_t exam_id, const nlohmann::json& body);  // {questions, minutes}
  nlohmann::json mock_test_json(int64_t id);  // solutions only once it is finished
  void save_mock_answer(int64_t id, const nlohmann::json& body);
  nlohmann::json finish_mock_test(int64_t id);
  nlohmann::json grade_mock_test(int64_t id, const nlohmann::json& body);
  nlohmann::json schedule_mock_test(int64_t id);
  void delete_mock_test(int64_t id);

  nlohmann::json status();

  // uploads: images and PDFs
  std::string save_upload(const std::string& filename, const std::string& data);

  fsrs::Params fsrs_params();

 private:
  friend class SyncApply;  // writes what came from another device, see sync_apply.hpp
  void changed(int64_t id);
  void follow_template(int64_t id, const std::function<void()>& change);
  void follow_folder(const std::string& from, const std::string& to);
  MockTest mock_test_now(int64_t id);
  nlohmann::json exam_json(const Exam& e);
  void parse_exam(const nlohmann::json& body, std::string& name, int64_t& date, std::vector<int64_t>& notes);


  NoteStore& store_;
  StudyOptions study_;
  NoteOptions note_options_;
  std::mutex daily_mu_;
  std::mutex study_mu_;
  SemanticIndex& semantic_;
  Vault& vault_;
};

int64_t now_ms();
// Accepts "2026-02-14", "2026-02-14T09:00" or unix milliseconds.
int64_t parse_date(const nlohmann::json& v);
