#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

#include "note_store.hpp"

// Mirrors every note to a Markdown file in a folder that can be opened as an
// Obsidian vault, and imports edits made there:
//
//   vault/
//     Zellbiologie.md          ← one file per note, file name = title
//     Ordner/Mitose.md         ← subfolders are kept
//     attachments/ab12….png    ← uploaded images
//
// Each file carries `synapse-id` in its front matter so renames in Obsidian
// keep the note (and its flashcard history). The folder is polled every
// two seconds; files changed by other apps are re-imported.
class Vault {
 public:
  using Callback = std::function<void(int64_t note_id)>;
  // Told when a note ("A/B.md") or a folder ("A") has a new path. Runs with the vault locked; set it before start().
  std::function<void(const std::string& from, const std::string& to)> on_moved;

  Vault(NoteStore& store, std::filesystem::path root, Callback on_changed, Callback on_removed);
  ~Vault();

  // Initial sync plus background watcher.
  void start();

  // Called after a note was created/updated through the API. `folder`
  // (vault-relative, "" = root) places a new note or moves an existing one.
  void export_note(int64_t id, std::optional<std::string> folder = std::nullopt);
  // Called before a note is deleted through the API; returns where its file went (".trash/…", "" = nowhere).
  std::string remove_note(int64_t id);

  // Folders are plain directories. A note "A/B.md" can have subpages in the
  // folder "A/B/" (Obsidian's folder-note convention).
  std::vector<std::string> folders();
  std::string create_folder(const std::string& rel);
  void rename_folder(const std::string& from, const std::string& to);
  bool remove_empty_folder(const std::string& rel);  // only if nothing but empty folders is in it
  std::string trash_folder(const std::string& rel);  // returns where it went
  // Folder holding the subpages of a note ("A/B.md" → "A/B").
  std::optional<std::string> subpage_folder(int64_t id);

  // --- .trash (also used by Obsidian): deleted notes as files ---
  struct TrashFile {
    std::string path;    // ".trash/Bio/Zelle.md"
    std::string title;
    std::string folder;  // where it was, as far as the path tells: "Bio"
    std::string body;    // Markdown, only from read_trash
    int64_t at = 0;      // last change of the file, unix ms
  };
  std::vector<TrashFile> trash_files();
  // `path` has to be one that trash_files() lists.
  std::optional<TrashFile> read_trash(const std::string& path);
  // Writes a restored note into `folder`, with the front matter of its file in .trash, which is then removed.
  void restore_note(int64_t id, const std::string& folder, const std::string& trash);
  void remove_trash(const std::string& path);

  // Normalises user input to a safe vault-relative folder path.
  static std::string clean_folder(const std::string& rel);
  // Windows keeps CON, NUL, COM1 … for devices, also with an ending: "Nul" becomes "Nul-". For the names of new files on
  // every system, as a vault may move to another computer.
  static std::string no_device(const std::string& name);
  // Nothing on the way to `file` (which need not exist yet) is a link that leads out of `root`.
  static bool stays_inside(const std::filesystem::path& root, const std::filesystem::path& file);

  const std::filesystem::path& root() const { return root_; }
  std::filesystem::path attachments() const { return root_ / "attachments"; }

  // One polling pass (public for tests).
  void scan() { scan(nullptr); }
  // Another number means that a folder or a canvas was added, changed or removed, as of the last pass.
  uint64_t files_version() const { return files_version_; }

 private:
  void export_locked(const Note& note, const std::optional<VaultEntry>& entry,
                     const std::optional<std::string>& folder = std::nullopt, std::vector<std::string> front = {});
  void move_prefix(const std::string& from, const std::string& to);
  void import_file(const std::string& rel, const std::string& text, int64_t mtime, std::optional<int64_t> note_id);
  void check_inside(const std::filesystem::path& rel) const;
  std::string unique_path(const std::string& wanted, int64_t note_id);
  void watch();
  void scan(NoteStore::Bulk* bulk);

  NoteStore& store_;
  std::filesystem::path root_;
  Callback on_changed_, on_removed_;

  // Scans a tracked file must be missing in a row before its note is deleted (~6 s with the 2 s poll).
  static constexpr int kMissingScans = 3;
  std::map<int64_t, int> missing_;
  std::set<std::string> failed_;  // files that could not be imported (reported once)
  bool warned_empty_ = false;
  std::atomic<uint64_t> files_version_{0};

  std::mutex mu_;
  std::mutex stop_mu_;
  std::condition_variable stop_cv_;
  bool stop_ = false;
  std::thread thread_;
};
