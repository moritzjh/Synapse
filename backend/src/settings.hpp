#pragma once

#include <filesystem>
#include <json.hpp>
#include <mutex>
#include <string>

// User settings, kept in settings.json in the config folder:
//
//   {"vault": "/home/me/Documents/Synapse", "recent_vaults": [...],
//    "study": {"new_cards_per_day": 20, "desired_retention": 0.9},
//    "ai": {"provider": "openai", "base_url": "", "model": "", "key": "sk-…"}}
//
// The file is only readable by the user (it may hold an API key).
class Settings {
 public:
  explicit Settings(std::filesystem::path file);

  nlohmann::json get();
  // Merges `patch` into the stored settings (objects are merged, null removes a key) and saves.
  nlohmann::json update(const nlohmann::json& patch);
  // The same, but only if there is something at `where` ("/devices/1a2b"): what was removed a moment ago stays away.
  void update_existing(const std::string& where, const nlohmann::json& patch);
  // The file is there but could not be read; get() is empty then.
  bool damaged() const { return damaged_; }
  const std::filesystem::path& file() const { return file_; }

 private:
  void save_locked();

  std::filesystem::path file_;
  nlohmann::json data_ = nlohmann::json::object();
  bool damaged_ = false;
  std::mutex mu_;
};

namespace paths {
// UTF-8 std::string <-> path on every platform (Windows paths are UTF-16 internally).
std::string str(const std::filesystem::path& p);
std::filesystem::path from(const std::string& utf8);
std::filesystem::path home();
// SYNAPSE_CONFIG_DIR, else %APPDATA%\Synapse, ~/Library/Application Support/Synapse or ~/.config/synapse.
std::filesystem::path config_dir();
// ~/Documents/Synapse (or ~/Synapse when there is no Documents folder).
std::filesystem::path default_vault();
// "~/Notes" → "/home/me/Notes"
std::filesystem::path expand(const std::string& p);
}  // namespace paths
