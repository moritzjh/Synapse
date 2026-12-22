#pragma once

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <json.hpp>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Daily copies of the database. The notes are files of their own, but what was learned, exams and chats are only in
// there. The copies lie in the config folder, not next to the database, and hold everything that cannot be
// calculated again:
//
//   <config>/backups/<vault>/<time in ms>/synapse.db, synapse.chats.db, …
//
// After an old database was put back, the files of the vault still count: the scan at the start (vault.cpp) takes over
// everything that changed in them since.
class Backups {
 public:
  Backups(const std::filesystem::path& config_dir, std::filesystem::path db, std::filesystem::path vault);
  ~Backups();

  // Before the databases are opened: puts back what was asked for with restore(), and replaces a database that is
  // damaged or gone by its newest copy. The damaged one is kept next to it.
  void before_open();
  // Makes a copy each day from now on. Everything must be open and migrated.
  void start();

  // {items: [{id, at, bytes}], recovered: {at, from} | null}, newest first
  nlohmann::json list();
  void make();
  // Takes effect with the next before_open(). The current state is copied first. False if there is no such copy.
  bool restore(const std::string& id);

  static constexpr int64_t kEvery = 24 * 3'600'000ll;
  static constexpr uintmax_t kMaxBytes = 500ull * 1024 * 1024;  // of all copies, but the last two always stay
  // Which of these (newest first) are kept: the last two, one a day for a week, one a week for a month
  static std::vector<bool> keep(const std::vector<int64_t>& times);
  // Whether the last day has no copy yet
  static bool due(const std::vector<int64_t>& times, int64_t now);

 private:
  std::vector<std::filesystem::path> files() const;  // the databases worth keeping
  std::vector<int64_t> times() const;                // newest first
  std::filesystem::path copy_of(int64_t time, const std::filesystem::path& file) const;
  void prune();

  const std::filesystem::path dir_, db_, vault_;
  std::mutex mu_;  // one copy at a time
  std::mutex stop_mu_;
  std::condition_variable stop_cv_;
  bool stop_ = false;
  std::thread thread_;
};
