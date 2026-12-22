#pragma once

#include <cstdint>
#include <filesystem>
#include <json.hpp>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Canvases: boards of cards and arrows, kept as .canvas files in the vault in the open JSON Canvas
// format (jsoncanvas.org, 1.0) that Obsidian uses. The files are the only copy, there is nothing about
// them in the database: a canvas is known by its path ("Uni/Overview.canvas").
//
// What Synapse does not know in a file is kept as it is. All methods throw ServiceError for bad requests.
class CanvasFiles {
 public:
  explicit CanvasFiles(std::filesystem::path vault) : root_(std::move(vault)) {}

  nlohmann::json list();                         // [{path, title, updated_at}]
  // … plus text (the file) and hash; `readable` is false for a file that is not a canvas.
  nlohmann::json read(const std::string& path);
  nlohmann::json create(const std::string& folder, const std::string& title, const std::string& text);
  // `base` is the hash of the text this change started from. If the file is a different one by now this
  // throws 409, unless `copy` is set: then that other version is kept beside it as "… (conflict).canvas".
  nlohmann::json write(const std::string& path, const std::string& text, const std::string& base, bool copy);
  nlohmann::json move(const std::string& path, const std::string& folder, const std::string& title);
  void remove(const std::string& path);          // to .trash
  nlohmann::json search(const std::string& query);  // [{path, title, snippet}]

  // A note or folder has a new place: the cards that show it follow. Called while the vault is locked,
  // so nothing in this class may ask the vault for anything. Never throws.
  void follow(const std::string& from, const std::string& to) noexcept;

  // Canvases in .trash, in the form Service::trash() has for notes, plus kind = "canvas".
  nlohmann::json trash();
  static bool is_trash_key(const std::string& key);
  bool restore(const std::string& key);          // false if there is no such file
  bool purge(const std::string& key);

  // An image or PDF anywhere in the vault that a card shows.
  std::filesystem::path media(const std::string& path, std::string& type);

 private:
  struct File {
    std::string path;
    int64_t at = 0;  // unix ms
  };
  std::vector<File> scan(const std::filesystem::path& dir, bool trash);
  std::filesystem::path existing(const std::string& path);
  std::string free_path(const std::string& folder, const std::string& title);
  nlohmann::json info(const std::string& path);
  std::filesystem::path to_trash(const std::string& path);
  void before_loss(const std::string& path, const std::string& before, const std::string& after);

  // The fullest text of a canvas since Synapse started, to notice when most of it is deleted.
  struct Session {
    std::string text;
    size_t cards = 0;
    bool kept = false;
  };
  std::filesystem::path root_;
  std::mutex mu_;
  std::map<std::string, Session> sessions_;
};
