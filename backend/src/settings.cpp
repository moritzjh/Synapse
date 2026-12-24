#include "settings.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {
std::string env(const char* name) {
  const char* v = std::getenv(name);
  return v ? v : "";
}
}  // namespace

namespace paths {

std::string str(const fs::path& p) {
  auto u = p.u8string();
  return std::string(u.begin(), u.end());
}

fs::path from(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

fs::path home() {
#ifdef _WIN32
  std::string h = env("USERPROFILE");
#else
  std::string h = env("HOME");
#endif
  return h.empty() ? fs::current_path() : fs::path(h);
}

fs::path config_dir() {
  if (auto d = env("SYNAPSE_CONFIG_DIR"); !d.empty()) return d;
#if defined(_WIN32)
  if (auto d = env("APPDATA"); !d.empty()) return fs::path(d) / "Synapse";
  return home() / "AppData" / "Roaming" / "Synapse";
#elif defined(__APPLE__)
  return home() / "Library" / "Application Support" / "Synapse";
#else
  if (auto d = env("XDG_CONFIG_HOME"); !d.empty()) return fs::path(d) / "synapse";
  return home() / ".config" / "synapse";
#endif
}

fs::path default_vault() {
  std::error_code ec;
  fs::path docs = home() / "Documents";
  return fs::is_directory(docs, ec) ? docs / "Synapse" : home() / "Synapse";
}

fs::path expand(const std::string& p) {
  if (p == "~") return home();
  if (p.rfind("~/", 0) == 0 || p.rfind("~\\", 0) == 0) return home() / from(p.substr(2));
  return from(p);
}

}  // namespace paths

Settings::Settings(fs::path file) : file_(std::move(file)) {
  std::ifstream in(file_, std::ios::binary);
  if (!in) {
    std::error_code ec;
    damaged_ = fs::exists(file_, ec) || ec;
    if (damaged_) std::cerr << "cannot open settings file " << file_ << "\n";
    return;
  }
  json j = json::parse(in, nullptr, false);
  if (j.is_object()) data_ = std::move(j);
  else damaged_ = true, std::cerr << "ignoring unreadable settings file " << file_ << "\n";
}

json Settings::get() {
  std::lock_guard lock(mu_);
  return data_;
}

json Settings::update(const json& patch) {
  std::lock_guard lock(mu_);
  data_.merge_patch(patch);
  save_locked();
  return data_;
}

void Settings::update_existing(const std::string& where, const json& patch) {
  std::lock_guard lock(mu_);
  const json::json_pointer at(where);
  if (!data_.contains(at)) return;
  data_[at].merge_patch(patch);
  save_locked();
}

void Settings::save_locked() {
  std::error_code ec;
  fs::create_directories(file_.parent_path(), ec);
  fs::path tmp = file_;
  tmp += ".tmp";
  {
    fs::remove(tmp, ec);
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, ec);  // before there is anything to read
    if (!out) throw std::runtime_error("cannot write " + file_.string());
    out << data_.dump(2) << "\n";
    out.close();
    if (!out) {  // e.g. disk full: keep the old file
      fs::remove(tmp, ec);
      throw std::runtime_error("cannot write " + file_.string());
    }
  }
  fs::rename(tmp, file_, ec);
  if (ec) throw std::runtime_error("cannot save settings: " + ec.message());
}
