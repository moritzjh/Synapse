#pragma once

#include <cstdint>
#include <json.hpp>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "db.hpp"

// Earlier versions of notes, the trash, and the change log that device sync builds on
// (see docs/SYNC_DESIGN.md).
//
// A version is the text of a note *before* a change. Text is cut into chunks at content-defined
// places and every chunk is stored once, so a version costs about as much as what changed.
//
// Everything is keyed by the note's `uid`, a random id that stays the same for the life of a note
// on every device. The number in `notes.id` is local and may be used again after a deletion.

// How a change to a note came about.
struct SaveInfo {
  const char* why = "edit";  // "edit" | "file" | "ai" | "import" | "restore" | "sync"
  bool keep = false;         // always keep the text from before, not only once per some minutes
  int64_t base = 0;          // updated_at of the text the writer started from (0 = unknown)
  int64_t* kept = nullptr;   // receives the id of the version kept before this change (0 = none)
  int64_t expect = 0;        // change nothing unless this is still the updated_at of the note …
  bool* stale = nullptr;     // … and tell so here (set both or none)
  std::string editor = {};   // which window writes this ("" = unknown), see NoteStore::text_before_others
};

struct Version {
  int64_t id = 0;
  int64_t at = 0;      // when this text was last changed
  std::string reason;  // why it was kept: a SaveInfo::why, or "removed" | "other" | "deleted"
  std::string title;
  int64_t size = 0;    // bytes of the content
};

struct DeletedNote {
  std::string uid;
  int64_t note_id = 0;   // local id it had
  std::string title;
  std::string path;      // where its Markdown file was, e.g. "Bio/Zelle.md"
  std::string trash;     // where the file is now, e.g. ".trash/Bio/Zelle.md" (empty = nowhere)
  std::string batch;     // folder it was deleted with (empty = deleted by itself)
  int64_t at = 0;
  int64_t version = 0;   // its last text
};

struct Change {
  int64_t seq = 0;
  std::string kind;  // note | card | exam | folder_meta | folder
  std::string uid;
  std::string op;    // put | delete; for folders: create | move | delete
  int64_t at = 0;
  nlohmann::json data;  // folders: {from, to}
};

// Text of a note at one moment, as NoteStore hands it over.
struct NoteText {
  std::string uid, title, content, text;
  int64_t created_at = 0, updated_at = 0;
};

// Not thread-safe: NoteStore calls it while holding its lock, inside a transaction.
class History {
 public:
  explicit History(Db& db) : db_(db) {}

  // Creates the tables and gives existing notes and exams their uid. Safe to call on every start.
  void migrate();

  // After a note changed from `old` to (title, content, text): keeps `old` if that makes sense.
  void saved(const NoteText& old, const std::string& title, const std::string& content, const std::string& text,
             const SaveInfo& info, int64_t now);
  // Keeps a text now; returns the version (an equal one that exists already is used again).
  int64_t keep(const NoteText& n, const std::string& reason, int64_t now);

  std::vector<Version> list(const std::string& uid);
  std::optional<Version> get(const std::string& uid, int64_t version, std::string& content);
  // The text a note had at `at` (its updated_at then), if it was kept; 0 = no.
  int64_t version_at(const std::string& uid, int64_t at);

  // --- trash ---
  void deleted(int64_t note_id, const NoteText& n, const std::string& path, const std::string& trash,
               const std::string& batch, int64_t now);
  std::vector<DeletedNote> trash();
  std::optional<DeletedNote> trashed(const std::string& uid);
  // The deleted note a returning file belongs to ("" = none).
  std::string uid_of_returning(int64_t note_id, const std::string& title);
  // The note exists again under its old uid: puts it back into its exams.
  void undeleted(int64_t note_id, const std::string& uid);
  void purge(const std::string& uid);  // for good, with all versions

  // --- learning progress of cards that disappeared, so that it returns together with them ---
  void remember_card(int64_t card_id, const std::string& note_uid);
  bool remembers(const std::string& note_uid);
  void recall_card(int64_t card_id, const std::string& note_uid, const std::string& key);

  // --- change log ---
  void log_folder(const std::string& op, const std::string& from, const std::string& to);
  std::vector<Change> changes(int64_t since, int limit);

  // --- keeping it small ---
  void thin(const std::string& uid, int64_t now);  // fewer versions the older they are
  void prune(int64_t now, int64_t max_bytes = kMaxBytes);
  int64_t bytes();

  static constexpr int64_t kMergeMs = 10 * 60'000;           // edits within this time become one version
  static constexpr int64_t kMaxBytes = 300ll * 1024 * 1024;  // of all versions together
  static constexpr int kMaxPerNote = 300;

 private:
  void remove_version(int64_t id);

  // What is going on in a note right now, to notice text that is deleted bit by bit.
  struct Session {
    std::string why;
    NoteText longest;
  };
  Db& db_;
  std::map<std::string, Session> sessions_;
  int kept_since_prune_ = 0;
};
