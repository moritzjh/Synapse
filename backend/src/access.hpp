#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <json.hpp>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "settings.hpp"

// Who may use Synapse from another device. Kept in access.json next to the settings:
//
//   {"lan": true, "password": "pbkdf2:<iterations>:<salt>:<hash>",
//    "devices": {"<id>": {"name", "kind", "hash", "created", "last_seen"}}}
//
// A device gets a random 256-bit token, either by entering a one-time pairing code or with the
// password. Only the SHA-256 of the token is stored, so the file does not let anyone in.
class Access {
 public:
  struct Denied : std::runtime_error {
    int status;
    Denied(int s, const std::string& why) : std::runtime_error(why), status(s) {}
  };

  // `fixed_password` (SYNAPSE_PASSWORD) wins over one set in the app; empty = none.
  Access(std::filesystem::path file, std::string fixed_password);

  bool lan();
  void set_lan(bool on);

  // access.json exists but cannot be read: nobody gets in until it is repaired or deleted, as it may
  // have held a password. With SYNAPSE_PASSWORD it is simply written anew.
  bool damaged() const { return store_.damaged() && fixed_.empty(); }
  bool has_password();
  bool password_fixed() const { return !fixed_.empty(); }
  // Empty removes it. Signs out every browser except `keep`.
  void set_password(const std::string& password, const std::string& keep = "");

  // One-time code, valid for five minutes; a new one replaces the old one.
  std::string new_code();
  static constexpr int kCodeSeconds = 300;

  // These return the token of the new device, or throw Denied. `limited`: a device in the same
  // network, which never gets the rights of somebody who signed in to the server.
  std::string pair(const std::string& code, const std::string& name, const std::string& address, bool limited);
  // `from`: who is asking. `known`: what a browser got at its last login; it is counted by itself, so that nobody
  // can keep the owner out by trying wrong passwords. It opens nothing.
  std::string login(const std::string& password, const std::string& name, const std::string& from, const std::string& known = "");
  std::string new_known();
  // Before the password is changed or removed: whoever only found an open browser must not be able to.
  void confirm_password(const std::string& password, const std::string& from);
  std::string add_key(const std::string& name);  // for programs (MCP)

  struct Device {
    std::string id;
    bool browser;  // signed in to a server; false = paired through the network, or a program
  };
  // The device this token belongs to.
  std::optional<Device> check(const std::string& token);
  nlohmann::json devices(const std::string& current);
  bool remove(const std::string& id);

  // For other passwords than the one of the server (shared pages). Slow on purpose.
  static std::string password_hash(const std::string& password);
  static bool password_matches(const std::string& hash, const std::string& password);

 private:
  std::string add(const std::string& name, const char* kind);
  struct Tries {
    int failures = 0;
    std::chrono::steady_clock::time_point last{}, blocked_until{};
  };
  void check_password(const std::string& password, const std::string& who, bool known);  // throws; the caller holds mu_
  std::string known_mac(const std::string& id);

  Settings store_;
  std::string fixed_;
  std::mutex mu_;
  std::string code_;
  std::chrono::steady_clock::time_point code_until_{};
  std::map<std::string, int> code_tries_;  // by address, so one device cannot use up the code for others
  std::map<std::string, Tries> tries_;
  // wrong passwords from all strangers together, against somebody with many addresses
  double left_ = kTogether;
  std::chrono::steady_clock::time_point left_at_ = std::chrono::steady_clock::now();
  static constexpr double kTogether = 60, kSecondsEach = 20;
};

// Lets `synapse mcp` on the same machine in without a login: derived from secret.key, which only
// the owner can read. Empty if there is no key yet and `create` is false.
std::string local_token(const std::filesystem::path& config_dir, bool create);

struct LanAddress {
  std::string ip;
  std::string kind;  // "lan" or "tailscale"
};
// IPv4 addresses other devices can reach this computer at, the most likely one first.
std::vector<LanAddress> lan_addresses();
