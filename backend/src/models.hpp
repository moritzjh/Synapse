#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <json.hpp>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Loads a file into `to` and compares it with its SHA-256 digest. `done` counts the bytes. Returns "" or
// what went wrong: "not-writable" | "cancelled" | "checksum" | "download: …".
std::string download_file(const std::string& url, const std::filesystem::path& to, const std::string& sha256, std::atomic<uint64_t>& done,
                          std::atomic<bool>& cancel);

// Embedding models for "similar notes": the one shipped with the app ("builtin") and
// optional, larger ones that are downloaded on request into <config>/models/<id>.
//
// Downloads are pinned to a fixed revision and checked against SHA-256 digests, so the
// files cannot change underneath the app.
class ModelManager {
 public:
  struct File {
    std::string path;    // in the repository
    std::string target;  // in the model directory
    uint64_t size;
    std::string sha256;
  };
  struct Model {
    std::string id;
    std::string label;
    std::string repo;
    std::string revision;
    std::vector<File> files;
    nlohmann::json config;  // synapse.json
    bool superseded = false;  // only shown to those who have it
  };

  // `builtin_dir` may be empty (no model shipped, e.g. a server without SYNAPSE_MODEL).
  ModelManager(std::filesystem::path dir, std::string builtin_dir);
  ~ModelManager();

  static const std::vector<Model>& catalog();

  // Directory of an installed model ("builtin" → the shipped one); empty if not installed.
  std::string dir_of(const std::string& id) const;

  // Starts a download in the background; false if one is already running or the id is unknown.
  bool download(const std::string& id);
  void cancel();
  // Removes a downloaded model.
  bool remove(const std::string& id);

  // {"models": [...], "download": {...} | null} for the settings page; `active` is the model in use.
  nlohmann::json describe(const std::string& active) const;

 private:
  void run(Model m);

  std::filesystem::path dir_;
  std::string builtin_dir_;
  std::thread thread_;
  mutable std::mutex mu_;
  std::string job_id_;
  std::string job_error_;
  bool job_running_ = false;
  std::atomic<uint64_t> job_done_{0};
  uint64_t job_total_ = 0;
  std::atomic<bool> cancel_{false};
};
