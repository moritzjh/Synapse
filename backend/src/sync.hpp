#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <json.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "settings.hpp"
#include "sync_apply.hpp"
#include "sync_noise.hpp"
#include "sync_store.hpp"

// Keeps two copies of Synapse up to date (docs/SYNC_DESIGN.md). One of them starts every round: the one
// where the address of the other was entered. Partners are kept in sync.json in the settings folder:
//
//   {"key": "enc:v1:…", "name": "…", "peers": {"<id>": {"name", "open", "url", "auto", "added"}},
//    "vaults": {"<vault>": {"epoch", "high"}}}
//
// A partner is known by its public key. Being one gives access to /api/sync/* and to nothing else, and
// no token of a phone or a program opens /api/sync/*.
class Sync {
 public:
  struct Options {
    std::filesystem::path config_dir;
    std::filesystem::path backups;  // where the copy of the database goes before the first exchange
    // Study settings with the time they were set: gets those of the partner ({value, at}, null = only asking),
    // keeps the later ones and returns them.
    std::function<nlohmann::json(const nlohmann::json&)> study;
    CanvasFiles* canvases = nullptr;
    std::function<void(const std::string& from, const std::string& to)> uid_changed;  // see SyncApply
  };
  Sync(Service& svc, NoteStore& store, Options o);
  ~Sync();

  // --- for the person at this computer ---
  nlohmann::json status();
  void listen(bool on);                          // let another device connect for ten minutes
  void connect(const std::string& address);      // returns when the number can be compared
  void confirm(bool same);                       // is it the same number?
  void cancel_pairing();
  void rename(const std::string& name);  // how partners see this device
  void sync_now(const std::string& peer);
  void begin(const std::string& peer);           // yes to the first exchange
  void deletions(const std::string& peer, bool carry_out);
  void change(const std::string& peer, const nlohmann::json& body);  // {auto, url, name}
  void remove(const std::string& peer);
  nlohmann::json conflicts();
  void resolved(int64_t note_id);
  void resolved_canvas(const std::string& path);

  // --- /api/sync/*: for other devices. All input is untrusted. ---
  nlohmann::json pair_message(const nlohmann::json& body);
  std::string open_session(const std::string& message);                              // first message → second
  std::string box(const std::string& session, const std::string& sealed);
  bool has_session(const std::string& id);  // before a large body is read

  SyncStore& store() { return store_; }

  static constexpr size_t kMaxBox = 24 * 1024 * 1024;

  // Reported as JSON by the server: what a stranger may know.
  struct Refused : std::runtime_error {
    int status;
    Refused(int s, const std::string& why) : std::runtime_error(why), status(s) {}
  };

 private:
  std::vector<std::string> canvas_copies();  // second versions that wait for a decision
  using Clock = std::chrono::steady_clock;

  struct Peer {
    std::string id, name, key, url;
    bool automatic = true;
    int64_t added = 0;
  };
  // What is going on with a partner; only in memory.
  struct Live {
    std::string state = "idle";  // idle | syncing | offline | ask | ask_delete | error
    std::string error;
    nlohmann::json ask;
    int done = 0, total = 0;
    int64_t tried_at = 0, last_at = 0;
    bool wanted = false, manual = false, begin = false;
    int deletions = 0;  // 1 = carry out, 2 = keep the notes, for the next round only
    int failures = 0;
    Clock::time_point next{};
  };
  struct Session {
    std::mutex mu;
    std::string peer;
    noise::Cipher in, out;
    bool proven = false;
    Clock::time_point used;
  };
  struct Pairing {
    std::string state;  // listening | compare | waiting | done | failed
    std::string error, name, url, number;
    bool initiator = false, confirmed = false, other_confirmed = false;
    std::string id, key, nonce;
    std::unique_ptr<noise::Handshake> hs;
    noise::Cipher in, out;
    int step = 0;
    std::string peer;  // id, once saved
    Clock::time_point until{};
  };
  class Line;  // an encrypted connection to a partner

  std::vector<Peer> peers();
  std::optional<Peer> peer(const std::string& id);
  void save_peer(const Peer& p);
  std::string own_name();
  std::string epoch();
  void saw(int64_t seq);
  void finish_pairing();
  void poll_pairing();
  std::string pairing_number(const Pairing& p, const std::string& theirs) const;

  void work();
  void round(const Peer& p);
  void run_round(const Peer& p, Line& line);
  nlohmann::json handle(Session& s, const nlohmann::json& q);
  void set_state(const std::string& peer, const std::function<void(Live&)>& f);
  void backup();
  std::string pair_step(Pairing& p, int step, const std::string& data);

  SyncStore store_;
  SyncApply apply_;
  Options opt_;
  Settings file_;
  noise::KeyPair own_;

  std::mutex mu_;  // everything below
  std::map<std::string, Live> live_;
  std::map<std::string, std::shared_ptr<Session>> sessions_;
  std::optional<Pairing> pairing_;
  std::mutex server_mu_;  // one partner writes at a time
  std::mutex connect_mu_;

  std::atomic<bool> stop_{false};
  std::condition_variable wake_;
  std::thread worker_;
};
