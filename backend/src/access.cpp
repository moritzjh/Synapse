#include "access.hpp"

#include <algorithm>
#include <iostream>

#include "secrets.hpp"
#include "sha256.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int kIterations = 310000;
constexpr size_t kMinPassword = 8;
constexpr int64_t kHour = 3600 * 1000;
constexpr int64_t kForgetAfter = 365 * 24 * kHour;  // devices that were not used for a year

int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string hash_password(const std::string& password, const std::string& salt, int iterations) {
  return secrets::base64_encode(secrets::pbkdf2_sha256(password, salt, iterations));
}

bool password_ok(const std::string& stored, const std::string& password) {
  // pbkdf2:<iterations>:<salt>:<hash>
  size_t a = stored.find(':'), b = stored.find(':', a + 1), c = stored.find(':', b + 1);
  if (a == std::string::npos || b == std::string::npos || c == std::string::npos) return false;
  try {
    const int iterations = std::stoi(stored.substr(a + 1, b - a - 1));
    const std::string salt = secrets::base64_decode(stored.substr(b + 1, c - b - 1));
    return iterations > 0 && secrets::equal(hash_password(password, salt, iterations), stored.substr(c + 1));
  } catch (const std::exception&) {
    return false;
  }
}

std::string hex(const std::string& bytes) {
  static const char* d = "0123456789abcdef";
  std::string out;
  for (unsigned char c : bytes) out += {d[c >> 4], d[c & 15]};
  return out;
}

std::string clean_name(const std::string& raw) {
  std::string out;
  for (unsigned char c : raw)
    if (c >= 32 && c != 127) out += static_cast<char>(c);
  if (out.size() > 60) {
    size_t n = 60;
    while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80) --n;  // not inside a UTF-8 character
    out.resize(n);
  }
  return out.empty() ? "?" : out;
}

std::string new_password_hash(const std::string& password) {
  const std::string salt = secrets::random_bytes(16);
  return "pbkdf2:" + std::to_string(kIterations) + ":" + secrets::base64_encode(salt) + ":" + hash_password(password, salt, kIterations);
}

}  // namespace

std::string Access::password_hash(const std::string& password) { return new_password_hash(password); }
bool Access::password_matches(const std::string& hash, const std::string& password) { return password_ok(hash, password); }

Access::Access(std::filesystem::path file, std::string fixed_password) : store_(std::move(file)), fixed_(std::move(fixed_password)) {
  if (damaged())
    std::cerr << paths::str(store_.file()) << " is damaged. On a server nobody can log in until it is repaired. "
              << "Or delete it and set the password again.\n";
  // a changed SYNAPSE_PASSWORD signs everybody out, like changing it in the app does
  if (!fixed_.empty() && !password_ok(store_.get().value("password", ""), fixed_)) set_password(fixed_);
  json forget = json::object();
  const json all = store_.get().value("devices", json::object());
  for (const auto& [id, d] : all.items())
    if (d.value("last_seen", int64_t{0}) < now_ms() - kForgetAfter) forget[id] = nullptr;
  if (!forget.empty()) store_.update({{"devices", forget}});
}

bool Access::lan() { return store_.get().value("lan", false); }
void Access::set_lan(bool on) { store_.update({{"lan", on}}); }

bool Access::has_password() { return !store_.get().value("password", "").empty(); }

void Access::set_password(const std::string& password, const std::string& keep) {
  json patch = {{"password", nullptr}, {"devices", json::object()}};
  if (!password.empty()) {
    if (password.size() < kMinPassword) throw Denied(400, "password too short");
    if (password.size() > 1000) throw Denied(400, "password too long");
    patch["password"] = new_password_hash(password);
  }
  const json all = store_.get().value("devices", json::object());
  for (const auto& [id, d] : all.items())
    if (id != keep && d.value("kind", "") != "key") patch["devices"][id] = nullptr;
  store_.update(patch);
}

std::string Access::new_code() {
  // no 0/O, 1/I/L; 32 characters, so every byte maps evenly
  static const char* alphabet = "ABCDEFGHJKMNPQRSTUVWXYZ23456789*";
  std::string code;
  while (code.size() < 8)
    for (unsigned char c : secrets::random_bytes(16)) {
      const char ch = alphabet[c & 31];
      if (ch != '*' && code.size() < 8) code += ch;
    }
  std::lock_guard lock(mu_);
  code_ = code;
  code_until_ = Clock::now() + std::chrono::seconds(kCodeSeconds);
  code_tries_.clear();
  return code;
}

void Access::check_password(const std::string& password, const std::string& who, bool known) {
  const std::string stored = store_.get().value("password", "");
  if (damaged()) throw Denied(500, "access.json is damaged, see the log of the server");
  if (stored.empty()) throw Denied(403, "no password is set");
  const auto now = Clock::now();
  if (tries_.size() > 10000) tries_.clear();  // strangers must not fill the memory
  Tries& t = tries_[who];
  if (now - t.last > std::chrono::hours(1)) t = {};
  left_ = std::min(kTogether, left_ + std::chrono::duration<double>(now - left_at_).count() / kSecondsEach);
  left_at_ = now;
  if (now < t.blocked_until || (!known && left_ < 1)) throw Denied(429, "too many attempts, wait a moment");
  if (password.size() > 1000 || !password_ok(stored, password)) {
    if (!known) left_ -= 1;
    t.last = Clock::now();
    // five free attempts, then 2, 4, 8 … up to 64 seconds between them
    if (++t.failures >= 5) t.blocked_until = t.last + std::chrono::seconds(1 << std::min(6, t.failures - 4));
    throw Denied(403, "wrong password");
  }
  tries_.erase(who);
}

std::string Access::known_mac(const std::string& id) {
  return hex(secrets::derive("synapse-known-browser:" + id, store_.file().parent_path(), true)).substr(0, 32);
}

std::string Access::new_known() {
  const std::string id = hex(secrets::random_bytes(16));
  return id + known_mac(id);
}

std::string Access::pair(const std::string& raw, const std::string& name, const std::string& address, bool limited) {
  std::string code;
  for (unsigned char c : raw)
    if (std::isalnum(c)) code += static_cast<char>(std::toupper(c));
  std::lock_guard lock(mu_);
  int& tries = code_tries_[address];
  if (code_.empty() || Clock::now() > code_until_ || tries >= 10) throw Denied(403, "code expired");
  if (!secrets::equal(code, code_)) {
    tries++;
    if (code_tries_.size() > 500) code_.clear();  // of 850 billion codes
    throw Denied(403, "wrong code");
  }
  code_.clear();
  return add(name, limited ? "device" : "browser");
}

std::string Access::login(const std::string& password, const std::string& name, const std::string& from, const std::string& known) {
  const bool ours = known.size() == 64 && secrets::equal(known.substr(32), known_mac(known.substr(0, 32)));
  std::lock_guard lock(mu_);  // one check at a time: hashing is slow on purpose
  check_password(password, ours ? "known " + known : from, ours);
  return add(name, "browser");
}

void Access::confirm_password(const std::string& password, const std::string& from) {
  std::lock_guard lock(mu_);
  check_password(password, "change " + from, true);
}

std::string Access::add_key(const std::string& name) { return add(name, "key"); }

std::string Access::add(const std::string& name, const char* kind) {
  const std::string token = hex(secrets::random_bytes(32)), id = hex(secrets::random_bytes(8));
  store_.update({{"devices", {{id, {{"name", clean_name(name)}, {"kind", kind}, {"hash", Sha256::of(token)}, {"created", now_ms()}, {"last_seen", now_ms()}}}}}});
  return token;
}

std::optional<Access::Device> Access::check(const std::string& token) {
  if (token.size() != 64) return std::nullopt;
  const std::string hash = Sha256::of(token);
  const json all = store_.get().value("devices", json::object());
  for (const auto& [id, d] : all.items())
    if (secrets::equal(d.value("hash", ""), hash)) {
      if (d.value("last_seen", int64_t{0}) < now_ms() - kForgetAfter) return std::nullopt;
      if (d.value("last_seen", int64_t{0}) < now_ms() - kHour) store_.update_existing("/devices/" + id, {{"last_seen", now_ms()}});
      return Device{id, d.value("kind", "") == "browser"};
    }
  return std::nullopt;
}

json Access::devices(const std::string& current) {
  json out = json::array();
  const json all = store_.get().value("devices", json::object());
  for (const auto& [id, d] : all.items())
    out.push_back({{"id", id},
                   {"name", d.value("name", "?")},
                   {"kind", d.value("kind", "browser")},
                   {"created", d.value("created", int64_t{0})},
                   {"last_seen", d.value("last_seen", int64_t{0})},
                   {"current", id == current}});
  std::sort(out.begin(), out.end(), [](const json& a, const json& b) { return a["last_seen"] > b["last_seen"]; });
  return out;
}

bool Access::remove(const std::string& id) {
  if (!store_.get().value("devices", json::object()).contains(id)) return false;
  store_.update({{"devices", {{id, nullptr}}}});
  return true;
}

std::string local_token(const std::filesystem::path& config_dir, bool create) {
  try {
    return hex(secrets::derive("synapse-local-client", config_dir, create));
  } catch (const std::exception&) {
    return "";
  }
}

namespace {

uint32_t host_order(const in_addr& a) { return ntohl(a.s_addr); }

std::string text(uint32_t ip) {
  return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 255) + "." + std::to_string((ip >> 8) & 255) + "." + std::to_string(ip & 255);
}

// The address the system would use to reach the outside. Nothing is sent: connecting a UDP
// socket only looks up the route.
uint32_t default_route() {
  auto s = socket(AF_INET, SOCK_DGRAM, 0);
#if defined(_WIN32)
  if (s == INVALID_SOCKET) return 0;
#else
  if (s < 0) return 0;
#endif
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(9);
  to.sin_addr.s_addr = htonl(0xC0000201);  // 192.0.2.1, reserved for documentation
  uint32_t ip = 0;
  if (connect(s, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0) {
    sockaddr_in me{};
    socklen_t len = sizeof me;
    if (getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0) ip = host_order(me.sin_addr);
  }
#if defined(_WIN32)
  closesocket(s);
#else
  close(s);
#endif
  return ip;
}

}  // namespace

std::vector<LanAddress> lan_addresses() {
  std::vector<uint32_t> ips;
  if (uint32_t ip = default_route()) ips.push_back(ip);
#if defined(_WIN32)
  char host[256] = {};
  if (gethostname(host, sizeof host - 1) == 0) {
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, nullptr, &hints, &list) == 0) {
      for (auto* a = list; a; a = a->ai_next) ips.push_back(host_order(reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr));
      freeaddrinfo(list);
    }
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) == 0) {
    for (auto* a = list; a; a = a->ifa_next) {
      if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP)) continue;
      const std::string name = a->ifa_name;
      if (name.rfind("docker", 0) == 0 || name.rfind("br-", 0) == 0 || name.rfind("veth", 0) == 0) continue;
      ips.push_back(host_order(reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr));
    }
    freeifaddrs(list);
  }
#endif
  std::vector<LanAddress> out;
  for (uint32_t ip : ips) {
    if (ip >> 24 == 127 || ip >> 16 == 0xA9FE || ip == 0) continue;  // loopback, no DHCP
    const std::string s = text(ip);
    if (std::any_of(out.begin(), out.end(), [&](const auto& o) { return o.ip == s; })) continue;
    out.push_back({s, (ip & 0xFFC00000) == 0x64400000 ? "tailscale" : "lan"});  // 100.64.0.0/10
  }
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.kind < b.kind; });
  return out;
}
