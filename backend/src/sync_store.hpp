#pragma once

#include <cstdint>
#include <functional>
#include <json.hpp>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "note_store.hpp"

// What device sync reads from and writes to the database (docs/SYNC_DESIGN.md). Everything that travels
// between devices is a "thing" with a key and a value:
//
//   note:<uid>        {title, folder, content, created, updated}
//   card:<uid>/<key>  {reviews: [[ts, rating]], state: {…}}
//   explain:<uid>     {attempts: [[ts, score]]}
//   exam:<uid>        {name, date, notes: [uid]}
//   meta:<folder>     {color, icon}
//   canvas:<path>     {text}, a file of the vault; `canvas_text` reads it
//
// A value of null means: does not exist (any more). Local numbers never appear in a value.
struct SyncThing {
  nlohmann::json value;  // null = does not exist
  std::string hash;      // of what counts in it; "" = does not exist
  int64_t at = 0;        // when it last changed, from the change log
  int64_t stamp = 0;     // logical time of this state, see `adopt`
  int64_t version = 0;   // notes: updated_at, to notice a change in between
};

// What a device and its partner had after they last exchanged this thing.
struct SyncBase {
  std::string mine, theirs;  // hash on this side, hash on the other
  nlohmann::json value;
  int64_t at = 0;  // when this was noted; filled in by set_base
};

// A text a note once had here. `hash`: of title and content, the same on every device.
struct SyncText {
  int64_t until = 0;  // it was the current one at this time
  std::string hash, title, content;
};

struct SyncChange {
  int64_t seq = 0;
  std::string key;
  bool gone = false;
  int64_t at = 0;
};

// How far this vault is with one partner.
struct SyncLink {
  std::string vault, epoch;  // of the partner's vault
  int64_t got_notes = 0, got_rest = 0, sent = 0;
  int64_t linked_at = 0, last_at = 0;
};

// Thread-safe: takes the lock of the NoteStore.
class SyncStore {
 public:
  // Creates the tables. `device`: this computer. If the database was last used on another one, it was copied,
  // and everything it knows about partners belongs to that one.
  SyncStore(NoteStore& store, const std::string& device);

  std::string vault();  // random id of this vault on this device
  std::string offline_id();  // of these notes; unlike the one above it stays the same when they move to another computer
  bool ever_had(const std::string& note_uid);  // a note that is here, or was deleted, even for good
  int64_t last_seq();
  int count_notes();
  // The canvases there are now (path → hash), to find out what changed since the last call and note it in the change
  // log. `missing` is asked before one counts as deleted.
  void see_canvases(const std::string& root, const std::map<std::string, std::string>& now, const std::function<bool(const std::string&)>& missing);
  void wrote_canvas(const std::string& path, const std::string& hash);  // sync itself did; "" = deleted it
  int count_canvases();
  // Reads a canvas; throws if it is there but cannot be read.
  std::function<std::optional<std::string>(const std::string& path)> canvas_text;
  void backup(const std::string& file);  // a copy of the whole database

  enum class Kind { Notes, Rest, Folders };
  std::vector<SyncChange> changes(Kind kind, int64_t after, int64_t until, int limit);

  static std::string hash(const std::string& key, const nlohmann::json& value);
  SyncThing read(const std::string& key);

  // --- notes. `expect`: SyncThing::version of the text this is based on, 0 = there is no such note.
  // Returns the local id and the new version, or nothing if the note changed in between. `base` is saved in the
  // same transaction, so an interruption can never make sync believe something it has not done. ---
  std::optional<std::pair<int64_t, int64_t>> write_note(const std::string& uid, const nlohmann::json& value, int64_t expect, const std::string& peer, const SyncBase* base);
  int64_t note_id(const std::string& uid);
  std::string trash_file(const std::string& uid);
  // What a note was before, newest first: its versions and what it was when exchanged with any partner.
  std::vector<SyncText> earlier(const std::string& uid, int64_t since = 0);
  static std::string text_hash(const std::string& title, const std::string& content);
  // A note with this title and folder, whatever its uid ("" = none)
  std::string twin(const std::string& title, const std::string& folder);
  void change_uid(const std::string& from, const std::string& to);
  std::vector<int64_t> resolve_links();  // links to notes that arrived after the note with the link

  // --- the others ---
  // Joins the received reviews with the ones here; recalculates the schedule if both sides had new ones.
  void merge_card(const std::string& key, const nlohmann::json& value, const fsrs::Params& params);
  // Reviews given on a phone while there was no connection (time → rating). Those known already do not count again,
  // and one from before the last review here goes in at its place. False if there is no such card any more.
  bool add_reviews(const std::string& note_uid, const std::string& card_key, const std::map<int64_t, int>& reviews, const fsrs::Params& params);
  // The keys of all cards of a note, also of those that are not in it at the moment.
  std::vector<std::string> card_keys(const std::string& note_uid);
  void merge_explain(const std::string& key, const nlohmann::json& value);
  // Only if the hash of what is here is still `expect`.
  bool write_exam(const std::string& key, const nlohmann::json& value, const std::string& expect);
  bool write_meta(const std::string& key, const nlohmann::json& value, const std::string& expect);

  // --- partners ---
  std::optional<SyncLink> link(const std::string& peer);
  void set_link(const std::string& peer, const SyncLink& l);
  void forget(const std::string& peer, bool keep_link = false);  // bases, cursors, problems
  std::optional<SyncBase> base(const std::string& peer, const std::string& key);
  void set_base(const std::string& peer, const std::string& key, const std::optional<SyncBase>& b);
  // The partner is being told what this is now, so it no longer has what is in the base. Without this, going back to
  // that state (undo) would look like an echo and never be sent.
  void handed_out(const std::string& peer, const std::string& key, const SyncThing& t);
  // Every state a thing had here is remembered by its hash, with a stamp that is higher than that of all states before
  // it and that travels along. With three devices, a state everybody has left behind could otherwise go round for ever,
  // as each of them takes it for a change. `adopt`: this state of the partner is known here from now on.
  void adopt(const std::string& key, const std::string& hash, int64_t stamp);
  // We had `hash` before, and `ours` came after it.
  bool left_behind(const std::string& key, const SyncThing& ours, const std::string& hash, int64_t stamp);
  void tidy();  // after a round
  // things to send although nothing in them changed here
  std::vector<std::string> todo(const std::string& peer);
  void set_todo(const std::string& peer, const std::string& key, bool on);
  // things that could not be transferred: key → why
  std::vector<std::pair<std::string, std::string>> problems(const std::string& peer);
  void set_problem(const std::string& peer, const std::string& key, const std::string& why);  // "" = solved

  // Notes with a box "changed on two devices" or beside a second version of themselves.
  std::vector<NoteSummary> conflicts();
  void mark_copy(const std::string& uid);
  bool is_copy(int64_t note_id);
  void unmark_copy(int64_t note_id);
  std::vector<std::string> canvas_copies();  // paths
  void unmark_canvas(const std::string& path);

 private:
  SyncThing read_locked(const std::string& key);
  std::string to_wire(const std::string& content);
  std::string from_wire(const std::string& content);
  int64_t id_locked(const std::string& uid);
  void write_card_locked(const std::string& note_uid, const std::string& card_key, const fsrs::CardState& next, const std::map<int64_t, int>& reviews, bool began_here);
  std::string state(const std::string& key);
  void set_state(const std::string& key, const std::string& value);
  int64_t stamp_locked(const std::string& key, const std::string& hash, int64_t at);
  void see_locked(const std::string& key, const std::string& hash, int64_t stamp);
  void remember_text_locked(const std::string& key, const nlohmann::json& value);
  void set_base_locked(const std::string& peer, const std::string& key, const std::optional<SyncBase>& b);
  void log(const std::string& kind, const std::string& uid, const std::string& op);

  NoteStore& s_;
  Db& db_;
};

// "note:0123…" → {"note", "0123…"}; throws std::invalid_argument for anything that is not a valid key.
std::pair<std::string, std::string> split_key(const std::string& key);
bool is_uid(const std::string& s);
