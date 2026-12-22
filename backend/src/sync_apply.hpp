#pragma once

#include <functional>
#include <json.hpp>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "canvas_files.hpp"
#include "service.hpp"
#include "sync_store.hpp"

// The part of device sync that decides and writes. Knows nothing about networks: the other side is
// the interface `Partner`. The device that starts a round does all the merging; the other one only
// takes a change if it still has what the change is based on. So no text is ever merged twice.
class SyncApply {
 public:
  // More deletions than this share of all notes in one round are not carried out without asking.
  static constexpr int kAskShare = 4, kAskMin = 5;
  static constexpr size_t kMaxNote = 12 * 1024 * 1024, kMaxFile = 25 * 1024 * 1024, kMaxPage = 4 * 1024 * 1024;

  SyncApply(Service& svc, SyncStore& store, CanvasFiles* canvases = nullptr);
  void see_canvases();  // notes in the change log what happened to them

  // Two notes became one (the same file on both devices): what else refers to `from` has to follow.
  std::function<void(const std::string& from, const std::string& to)> on_uid_changed;

  // Checks something received as if it came from a stranger and brings it into its normal form.
  // Throws std::invalid_argument.
  static nlohmann::json clean(const std::string& key, const nlohmann::json& value);

  // What the other device can be asked while taking something from it.
  struct Partner {
    std::string id, name;
    std::function<nlohmann::json(const nlohmann::json&)> ask;
    bool keep_deleted = false;    // do not carry out deletions, send the notes back instead
    bool allow_deleted = false;   // the person said yes
    int notes_before = 0, deleted = 0;
    int conflicts = 0;
  };
  struct TooManyDeleted {};

  // --- the side that started the round ---
  // Takes over one received item {key, at, value, files}, merging if needed.
  void take(Partner& p, const nlohmann::json& item);
  // Sends own changes up to `until`. Returns how many things were sent.
  int send(Partner& p, int64_t after, int64_t until, const std::function<void(int done, int total)>& progress);
  // Keys of notes and canvases that `take` would delete / that were deleted here and still have to be there.
  int would_delete(const std::string& peer, const nlohmann::json& keys);
  std::vector<std::string> deleted_here(const std::string& peer, int64_t after, int64_t until);

  // --- the other side: answers one question {op, …} ---
  nlohmann::json answer(const std::string& peer, const nlohmann::json& q);

  // --- pairs of notes the user does not find similar. Few and small: all of them go across in every round, [a, b, active, at] ---
  nlohmann::json unlike();
  void take_unlike(const nlohmann::json& rows);

  // --- folders: {make: [...], drop: [...]} since `after` ---
  nlohmann::json folders(int64_t after, int64_t until);
  void take_folders(const nlohmann::json& f);
  void exported(int64_t note_id) { svc_.vault_.export_note(note_id); }

 private:
  struct File {
    int64_t size = 0;
    std::string sha;
  };
  nlohmann::json item(const std::string& key, const SyncThing& t);
  bool put_note(const std::string& uid, const nlohmann::json& v, const SyncThing& old, const std::string& peer, const SyncBase* base, bool follow);
  void drop_note(const std::string& uid);
  // The three return whether the partner's state is now one we have had, too.
  bool take_note(Partner& p, const std::string& key, nlohmann::json value, int64_t at, int64_t stamp, const nlohmann::json& files);
  bool write_canvas(const std::string& path, const std::optional<std::string>& before, const std::optional<std::string>& after);
  bool take_canvas(Partner& p, const std::string& key, nlohmann::json value, int64_t at, int64_t stamp, const nlohmann::json& files);
  bool take_record(Partner& p, const std::string& key, const nlohmann::json& value, int64_t at, int64_t stamp);
  void take_log(Partner& p, const std::string& key, const nlohmann::json& value);
  // The newest text both devices once had, but not older than `since`. Usually that is what they had after their
  // last exchange; with three devices, something newer may have reached both by way of the third.
  std::optional<SyncText> common_text(Partner& p, const std::string& key, const SyncThing& ours, const nlohmann::json& theirs, int64_t since);
  std::optional<nlohmann::json> merged(Partner& p, const nlohmann::json& base, const SyncThing& ours, const nlohmann::json& theirs, int64_t at);
  bool same_folder(const std::string& a, const std::string& b);
  nlohmann::json accept(const nlohmann::json& item);

  // attachments
  // `content`: of a note, or the text of a canvas (`key` tells which)
  std::vector<std::string> files_of(const std::string& key, const std::string& content);
  std::optional<File> file(const std::string& name);
  nlohmann::json file_list(const std::string& key, const std::string& content);
  std::string fetch_files(Partner& p, const std::string& key, std::string content, const nlohmann::json& files);
  void offer_files(Partner& p, const std::string& key, SyncThing& t);
  void store_file(const std::string& name, const std::string& data);

  Service& svc_;
  SyncStore& store_;
  CanvasFiles* canvases_;
  std::mutex files_mu_;
  std::map<std::string, std::pair<int64_t, File>> known_files_;  // by name, with the time of the file
  struct Upload {
    std::string name, sha, data;
    int64_t size = 0;
  };
  std::map<std::string, Upload> uploads_;  // one per partner
};

bool is_file_name(const std::string& name);  // of an attachment
