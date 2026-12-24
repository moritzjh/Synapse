#pragma once

#include <cstdint>
#include <functional>
#include <json.hpp>
#include <mutex>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "db.hpp"
#include "fsrs.hpp"
#include "history.hpp"

struct Note {
  int64_t id = 0;
  std::string title;
  std::string content;  // TipTap JSON document
  int64_t created_at = 0;
  int64_t updated_at = 0;
};

struct NoteSummary {
  int64_t id;
  std::string title;
  int64_t updated_at;
  std::string path = "";  // vault-relative Markdown file, e.g. "Bio/Zelle.md"
  int64_t created_at = 0;
};

struct SearchHit {
  int64_t id;
  std::string title;
  std::string snippet;
};

struct GraphEdge {
  int64_t source;
  int64_t target;
  std::string kind;  // "link" for [[wikilinks]], "semantic" for similar content
  double weight;
};

struct Graph {
  std::vector<NoteSummary> nodes;
  std::vector<GraphEdge> edges;
};

struct Card {
  int64_t id;
  int64_t note_id;
  std::string note_title;
  std::string kind;
  std::string front;
  nlohmann::json data;
  fsrs::CardState sched;
  int64_t exam_date = 0;  // nearest upcoming exam covering the note (0 = none)
  std::string note_uid, key;  // what it is on every device, unlike the id
};

struct Exam {
  int64_t id;
  std::string name;
  int64_t date;  // unix ms
  std::vector<int64_t> note_ids;
};

struct ExamProgress {
  int cards = 0;
  int new_cards = 0;
  int due = 0;
  int mastered = 0;  // cards with >= 90% predicted recall on exam day
  int new_today = 0; // new cards to learn today to be done in time
  double predicted_retention = 0;
};

// Which cards a review session covers; empty = all.
struct CardScope {
  int64_t exam_id = 0;
  std::string path;  // vault folder ("Uni/Bio") or note file ("Uni/Bio/Zelle.md")
};

// One mock exam (see mock_exam.hpp) and its questions.
struct MockTest {
  int64_t id, exam_id, started_at;
  int64_t ends_at;       // 0 = no time limit
  int64_t finished_at;   // 0 = still running
  int64_t scheduled_at;  // 0 = results not used for the review schedule
  int questions, graded, points;  // up to two points per question
};
struct MockQuestion {
  int position;
  int64_t card_id, note_id;
  std::string note_title, kind, front;
  nlohmann::json data, answer;
  std::optional<int> grade;
  bool automatic;  // graded by comparison, not by the user
};
using MockCheck = std::function<std::optional<int>(const std::string& kind, const nlohmann::json& data, const nlohmann::json& answer)>;

struct FolderMeta {
  std::string path, color, icon;
};

// How well the cards of one note are known right now.
struct NoteMastery {
  int64_t note_id = 0;
  int cards = 0;
  int new_cards = 0;
  int due = 0;
  double retention = 0;  // mean recall probability of the cards studied so far (0 if none)
};

// "These two notes are not similar", said by the user. Kept by uid, so it survives renaming and other devices understand it.
struct Unlike {
  std::string a, b;     // a < b
  bool active = true;   // false = taken back
  int64_t at = 0;
};

struct CardEmbedding {
  std::string text;  // what was embedded
  std::vector<float> vec;
};

struct ReviewStats {
  int due = 0;           // learning + review cards due now
  int new_available = 0; // new cards that may still be introduced today
  int total = 0;
  int reviewed_today = 0;
};

struct EmbedJob {
  int64_t id;
  int64_t version;  // note.updated_at at the time the text was read
  std::string text;
};

struct VaultEntry {
  int64_t note_id;
  std::string path;  // relative to the vault root
  std::string hash;
  int64_t mtime;
};

struct Neighbor {
  int64_t id;
  std::string title;
  float score;
};

// All persistence (notes, links, cards, embeddings). Thread-safe.
class NoteStore {
 public:
  explicit NoteStore(const std::string& db_path);

  // Another number means that something may have changed: notes, cards, reviews, exams …
  int64_t changes();

  // Reading a whole folder of notes: written together, not each on its own, which takes far longer. One at a time.
  class Bulk {
   public:
    explicit Bulk(NoteStore& store);
    ~Bulk();
    void one_more();  // after each note
   private:
    void finish();
    NoteStore& store_;
    std::unique_ptr<Tx> tx_;
    int count_ = 0;
  };

  // --- notes ---
  std::vector<NoteSummary> list();
  std::map<int64_t, int64_t> content_sizes();  // bytes of each note
  std::optional<Note> get(int64_t id);
  // With the `uid` of a deleted note, that note comes back (history, learning progress, exams).
  Note create(const std::string& title, const std::string& content, const std::string& uid = "");
  std::optional<Note> update(int64_t id, const std::string& title, const std::string& content, const SaveInfo& info = {});
  // Keeps the text for the trash. `trash` is where the file went, `batch` the folder deleted with it.
  bool remove(int64_t id, const std::string& trash = "", const std::string& batch = "");

  // Notes whose stored content contains this text, for finding out where a file is used.
  std::vector<int64_t> containing(const std::string& text);

  // --- history and trash, see history.hpp ---
  std::vector<Version> versions(int64_t id);
  std::optional<std::pair<Version, std::string>> version(int64_t id, int64_t version);  // with its content
  int64_t keep_version(int64_t id, const std::string& reason);  // the current text; 0 if there is no such note
  // For merging after somebody else (device sync, another window, a program) changed a note under an open editor.
  // `other`: that happened since `at`. `base`: the text the editor started from, if it is still known.
  struct Before {
    bool other = false;
    std::optional<NoteText> base;
  };
  Before text_before_others(int64_t id, int64_t at, const std::string& editor);
  // Keeps what was typed as a version of its own; returns the `at` it can be found by.
  int64_t keep_typed(int64_t id, const std::string& title, const std::string& content, const std::string& editor);
  // The same for a note that was deleted meanwhile: its last text in the trash. Returns its uid, "" = not there.
  std::string keep_in_trash(int64_t id, const std::string& title, const std::string& content);
  std::vector<DeletedNote> trash();
  std::optional<std::pair<DeletedNote, std::string>> trashed(const std::string& uid);
  std::string uid_of_returning(int64_t note_id, const std::string& title);
  void purge(const std::string& uid);
  std::string uid(int64_t id);
  int64_t id_of(const std::string& uid);  // 0 = there is no such note (any more)
  void log_folder(const std::string& op, const std::string& from, const std::string& to);
  std::vector<Change> changes(int64_t since, int limit = 1000);
  // For tests: thinning out as if it was `now`, and the size limit.
  void prune_history(int64_t now, int64_t max_bytes);
  int64_t history_bytes();

  std::vector<SearchHit> search(const std::string& query, int limit);
  std::vector<NoteSummary> backlinks(int64_t id);
  Graph graph();

  // --- flashcards ---
  void set_template_folders(const std::vector<std::string>& folders);  // cards of notes in there are left out everywhere
  std::vector<Card> note_cards(int64_t note_id);
  // ahead_ms: also cards still being learned that come back within this time
  std::vector<Card> review_queue(int64_t now_ms, int new_per_day, int limit, const CardScope& scope = {}, int64_t ahead_ms = 0);
  std::optional<Card> card(int64_t id);
  std::optional<Card> review_card(int64_t id, fsrs::Rating rating, int64_t now_ms, const fsrs::Params& params = {});
  // Progress from another app. Only for cards nobody has learned here yet: false for all others.
  bool start_with(int64_t card_id, const fsrs::CardState& progress);
  ReviewStats review_stats(int64_t now_ms, int new_per_day, const CardScope& scope = {});
  // One entry per note that has cards.
  // `at_ms` in the future forecasts; `study_minutes` per day simulates studying until then (0 = no studying).
  std::vector<NoteMastery> note_mastery(int64_t now_ms, int64_t at_ms, int study_minutes = 0);

  // --- confusable cards ---
  std::vector<Card> cards_in(const CardScope& scope);
  std::map<int64_t, CardEmbedding> card_embeddings(const std::string& model);
  void save_card_embedding(int64_t card_id, const std::string& model, const CardEmbedding& e);

  // --- "explain it" attempts ---
  std::optional<std::pair<int64_t, double>> last_explain_attempt(int64_t note_id);  // (ts, score)
  void add_explain_attempt(int64_t note_id, int64_t ts, double score);

  // --- folder colour / icon ---
  std::vector<FolderMeta> folder_meta();
  void set_folder_meta(const FolderMeta& m);  // empty colour and icon = remove
  void move_folder_meta(const std::string& from, const std::string& to);  // incl. subfolders
  void remove_folder_meta(const std::string& path);                       // incl. subfolders

  // --- exams ---
  std::vector<Exam> list_exams();
  std::optional<Exam> exam(int64_t id);
  Exam create_exam(const std::string& name, int64_t date, const std::vector<int64_t>& note_ids);
  std::optional<Exam> update_exam(int64_t id, const std::string& name, int64_t date, const std::vector<int64_t>& note_ids);
  bool delete_exam(int64_t id);
  ExamProgress exam_progress(const Exam& e, int64_t now_ms);

  // --- mock exams (mock_exam_store.cpp) ---
  std::optional<int64_t> create_mock_test(int64_t exam_id, int64_t started_at, int64_t ends_at, const std::vector<Card>& cards);  // none if one is running
  std::optional<MockTest> mock_test(int64_t id);
  std::vector<MockTest> mock_tests(int64_t exam_id);  // newest first
  std::vector<MockQuestion> mock_questions(int64_t test_id);
  bool save_mock_answer(int64_t test_id, int position, const std::string& answer);  // only while it is running
  void finish_mock_test(int64_t id, int64_t at, const MockCheck& check);
  void grade_mock_test(int64_t id, const std::vector<std::pair<int, int>>& grades);  // (position, grade)
  bool claim_mock_schedule(int64_t id, int64_t at);  // true once per test
  bool delete_mock_test(int64_t id);

  // --- markdown vault bookkeeping ---
  std::vector<VaultEntry> vault_entries();
  std::optional<VaultEntry> vault_entry(int64_t note_id);
  int64_t vault_owner(const std::string& path);  // the note whose file this is, 0 = none
  void set_vault_entry(const VaultEntry& e);
  void remove_vault_entry(int64_t note_id);  // the note stays and gets a new file

  // --- embeddings / semantic links ---
  std::vector<int64_t> stale_embeddings(const std::string& model);
  std::optional<EmbedJob> embed_job(int64_t id);
  // Stores the vector only if the note is still at `version`; returns false otherwise.
  bool save_embedding(int64_t id, const std::string& model, int64_t version, const std::vector<float>& vec);
  std::vector<std::pair<int64_t, std::vector<float>>> load_embeddings(const std::string& model);
  struct SemanticLink {
    int64_t a, b;
    float score;
  };
  // Replaces the semantic links of the whole vault.
  void replace_semantic_links(const std::vector<SemanticLink>& links);
  void set_semantic_links(int64_t id, const std::vector<std::pair<int64_t, float>>& neighbors);
  std::vector<std::pair<int64_t, int64_t>> link_pairs();  // [[links]] between notes that are here
  std::set<int64_t> linked(int64_t id);                     // of one note, in both directions
  // False if there is no such pair of notes.
  bool set_unlike(int64_t id, int64_t other, bool active);
  std::vector<std::pair<int64_t, int64_t>> unlike_pairs();  // of notes that are here
  std::vector<Unlike> unlike();                             // all, also those taken back
  bool merge_unlike(const std::vector<Unlike>& theirs);     // the later one wins; true if something changed
  std::vector<Neighbor> titles_for(const std::vector<std::pair<int64_t, float>>& scored);

 private:
  friend class SyncStore;  // what device sync reads and writes, see sync_store.hpp
  void migrate();
  void migrate_v2();
  // Returns the plain text. With the note's uid, the progress of vanishing cards is remembered.
  std::string index_note(int64_t id, const std::string& content, const std::string& uid = "");
  std::optional<NoteText> text_locked(int64_t id);
  void create_mock_exam_tables();
  std::vector<MockQuestion> mock_questions_locked(int64_t test_id);
  // Never the number of a deleted note: another window may still show that one, and would save into the new one.
  int64_t next_id_locked();
  std::optional<Note> get_locked(int64_t id);
  int new_introduced_today(int64_t now_ms, const CardScope& scope);
  int exam_new_quota(int64_t now_ms, int64_t exam_id, int64_t exam_date);
  int new_limit(int64_t now_ms, int new_per_day, const CardScope& scope);
  void set_exam_notes(int64_t exam_id, const std::vector<int64_t>& note_ids);
  std::optional<Exam> exam_locked(int64_t id);
  std::vector<Card> query_cards(Stmt& s);
  std::string in_scope(const CardScope& scope);

  std::string without_templates_;  // SQL condition
  std::mutex mu_;
  Db db_;
  History history_{db_};

  // The last texts of notes that are being edited, and which window wrote them. Two windows are open at the same
  // time, so this need not outlive the program.
  struct Recent {
    std::string uid, title, content, editor;
    int64_t at = 0;
  };
  static constexpr size_t kMaxRecent = 32 * 1024 * 1024;
  void wrote_locked(const NoteText& old, int64_t now, const std::string& editor);
  void remember_locked(Recent r);
  Before before_sync_locked(const NoteText& now, int64_t at);  // … if sync wrote since then
  std::optional<NoteText> version_locked(const std::string& uid, int64_t at);
  std::deque<Recent> recent_;
  size_t recent_bytes_ = 0;
  std::map<std::string, std::pair<int64_t, std::string>> last_writer_;  // uid → when, which window
};
