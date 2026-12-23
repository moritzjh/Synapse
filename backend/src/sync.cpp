#include "sync.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>

#include "content.hpp"
#include "markdown.hpp"
#include "secrets.hpp"
#include "sync_net.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <unistd.h>
#endif

using json = nlohmann::json;
namespace fs = std::filesystem;
using std::chrono::minutes;
using std::chrono::seconds;

namespace {

constexpr int kProtocol = 1;
constexpr const char* kPairing = "synapse-sync-1 pairing";  // prologues: a message of one kind is useless as the other
constexpr const char* kSession = "synapse-sync-1 session";
constexpr size_t kNonce = 32, kMaxAnswer = 64 * 1024 * 1024;

std::string hex(const std::string& bytes) {
  static const char* d = "0123456789abcdef";
  std::string out;
  for (unsigned char c : bytes) out += {d[c >> 4], d[c & 15]};
  return out;
}

std::string id_of(const std::string& key) { return hex(noise::blake2b(key).substr(0, 16)); }

std::string str(const json& j, const char* key) { return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : ""; }
int64_t num(const json& j, const char* key) {
  if (!j.is_object() || !j.contains(key) || !j[key].is_number_integer()) throw std::invalid_argument("invalid answer");
  return j[key].get<int64_t>();
}

std::string clean_name(const std::string& raw) {
  std::string out;
  for (unsigned char c : raw)
    if (c >= 32 && c != 127) out += static_cast<char>(c);
  size_t n = std::min<size_t>(60, out.size());
  while (n < out.size() && n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80) --n;  // whole characters
  out.resize(n);
  try {
    (void)json(out).dump();
  } catch (const json::exception&) {
    return "?";
  }
  return out.empty() ? "?" : out;
}

std::string computer_name() {
#if defined(_WIN32)
  const char* env = std::getenv("COMPUTERNAME");
  std::string name = env ? env : "";
#else
  char buf[256] = {};
  std::string name = gethostname(buf, sizeof buf - 1) == 0 ? buf : "";
#endif
  if (const size_t dot = name.find('.'); dot != std::string::npos) name.resize(dot);  // "Laptop.local"
  return name.empty() ? "Synapse" : clean_name(name);
}

json parse(const std::string& text) {
  json j = json::parse(text, nullptr, false);
  if (!j.is_object() || nested_deeper(j, 20)) throw std::invalid_argument("not a message of device sync");
  return j;
}

std::string dump(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// Something the person has to know; the UI has a sentence for each of them.
struct Problem : std::runtime_error {
  using std::runtime_error::runtime_error;
};

std::string new_epoch() { return hex(secrets::random_bytes(8)); }

}  // namespace

// ---- setting up --------------------------------------------------------------------------------

namespace {
noise::KeyPair own_key(Settings& file, const fs::path& dir) {
  const std::string sealed = file.get().value("key", "");
  if (!sealed.empty()) {
    try {
      return noise::key_pair_of(secrets::base64_decode(secrets::open(sealed, dir)));
    } catch (const std::exception& e) {
      std::cerr << "sync: the key of this device cannot be read, partners have to be connected again: " << e.what() << "\n";
    }
  }
  noise::KeyPair k = noise::new_key_pair();
  file.update({{"key", secrets::seal(secrets::base64_encode(k.secret), dir)}, {"peers", nullptr}});
  return k;
}
}  // namespace

Sync::Sync(Service& svc, NoteStore& store, Options o)
    : store_([&] {
        // the key exists before the database is asked whom it belongs to
        Settings file(o.config_dir / "sync.json");
        return SyncStore(store, id_of(own_key(file, o.config_dir).open));
      }()),
      apply_(svc, store_, o.canvases), opt_(std::move(o)), file_(opt_.config_dir / "sync.json"), own_(own_key(file_, opt_.config_dir)) {
  apply_.on_uid_changed = opt_.uid_changed;
  const std::string vault = store_.vault();
  const json known = file_.get().value("vaults", json::object()).value(vault, json::object());
  // Fewer changes than partners have seen already: a backup was put back. A new epoch tells them to compare everything.
  if (str(known, "epoch").empty() || store_.last_seq() < known.value("high", int64_t{0}))
    file_.update({{"vaults", {{vault, {{"epoch", new_epoch()}, {"high", store_.last_seq()}}}}}});
  worker_ = std::thread([this] { work(); });
}

Sync::~Sync() {
  {
    std::lock_guard lock(mu_);
    stop_ = true;
  }
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
}

std::string Sync::own_name() {
  const std::string name = str(file_.get(), "name");
  return name.empty() ? computer_name() : name;
}

std::string Sync::epoch() { return str(file_.get().value("vaults", json::object()).value(store_.vault(), json::object()), "epoch"); }

void Sync::saw(int64_t seq) {
  const std::string vault = store_.vault();
  if (file_.get().value("vaults", json::object()).value(vault, json::object()).value("high", int64_t{0}) < seq)
    file_.update({{"vaults", {{vault, {{"high", seq}}}}}});
}

std::vector<Sync::Peer> Sync::peers() {
  std::vector<Peer> out;
  const json all = file_.get().value("peers", json::object());
  if (!all.is_object()) return out;
  for (const auto& [id, p] : all.items()) {
    std::string key;
    try {
      key = secrets::base64_decode(str(p, "open"));
    } catch (const std::exception&) {
    }
    if (key.size() != 32 || id_of(key) != id) continue;
    out.push_back({id, str(p, "name"), key, str(p, "url"), p.value("auto", true), p.value("added", int64_t{0})});
  }
  return out;
}

std::optional<Sync::Peer> Sync::peer(const std::string& id) {
  for (auto& p : peers())
    if (p.id == id) return p;
  return std::nullopt;
}

void Sync::save_peer(const Peer& p) {
  file_.update({{"peers", {{p.id, {{"name", p.name}, {"open", secrets::base64_encode(p.key)}, {"url", p.url}, {"auto", p.automatic}, {"added", p.added}}}}}});
}

void Sync::set_state(const std::string& id, const std::function<void(Live&)>& f) {
  std::lock_guard lock(mu_);
  f(live_[id]);
}

// ---- pairing --------------------------------------------------------------------------------------
//
//   → e                       ← e, ee, s, es {name}        Noise XX: afterwards nobody else can listen in,
//   → s, se {name}            ← commitment to B            but it is not clear yet with whom one is talking
//   → A                       ← B                          two random numbers; the number on the screens follows
//   → "yes", once confirmed   ← "yes" | "wait" | "no"      from them and from everything said before
//
// Somebody in between has two different conversations and so two different numbers. B is fixed before
// A is known, so nobody can try numbers until both look the same: there is one attempt, one in a million.

namespace {
std::string commitment(const std::string& h, const std::string& b) { return noise::blake2b("Synapse pairing commitment" + h + b); }
}  // namespace

std::string Sync::pairing_number(const Pairing& p, const std::string& theirs) const {
  const std::string h = noise::blake2b("Synapse pairing number" + p.hs->hash() + (p.initiator ? p.nonce + theirs : theirs + p.nonce));
  uint64_t n = 0;
  for (int i = 0; i < 8; ++i) n = n << 8 | static_cast<unsigned char>(h[static_cast<size_t>(i)]);
  std::string digits = std::to_string(n % 1'000'000);
  digits.insert(0, 6 - digits.size(), '0');
  return digits.substr(0, 3) + " " + digits.substr(3);
}

void Sync::listen(bool on) {
  std::lock_guard lock(mu_);
  if (!on) return pairing_.reset();
  if (pairing_ && pairing_->state == "compare" && pairing_->until > Clock::now()) return;
  Pairing p;
  p.state = "listening";
  p.until = Clock::now() + minutes(10);
  pairing_ = std::move(p);
}

void Sync::cancel_pairing() { listen(false); }

json Sync::pair_message(const json& body) {
  const std::string id = str(body, "pair");
  const int step = body.contains("step") && body["step"].is_number_integer() ? body["step"].get<int>() : 0;
  std::string data;
  try {
    data = secrets::base64_decode(str(body, "data"));
  } catch (const std::exception&) {
    throw Refused(400, "invalid message");
  }
  std::lock_guard lock(mu_);
  if (!pairing_ || pairing_->initiator || Clock::now() > pairing_->until || pairing_->state == "failed") throw Refused(409, "not listening");
  Pairing& p = *pairing_;
  if (step == 1) {
    if (p.state != "listening") throw Refused(409, "busy");
    // whoever began and did not go on must not block the next one
    p.id = hex(secrets::random_bytes(16));
    p.step = 0;
    p.hs = std::make_unique<noise::Handshake>(noise::Handshake::XX, false, kPairing, own_);
  }
  if (!p.hs || (step != 1 && !secrets::equal(id, p.id)) || (step != p.step + 1 && !(step == 4 && p.step == 4))) throw Refused(409, "not listening");
  try {
    const std::string answer = pair_step(p, step, data);
    p.step = step;
    return {{"pair", p.id}, {"data", secrets::base64_encode(answer)}};
  } catch (const noise::Error&) {
    if (p.state == "listening") p.hs.reset(), p.step = 0;  // go on waiting for somebody who does it right
    else p.state = "failed", p.error = "broken";
    throw Refused(400, "invalid message");
  }
}

std::string Sync::pair_step(Pairing& p, int step, const std::string& data) {
  if (step == 1) {
    p.hs->read(data);
    return p.hs->write(dump({{"name", own_name()}, {"proto", kProtocol}}));
  }
  if (step == 2) {
    const json hello = parse(p.hs->read(data));
    if (p.hs->remote() == own_.open) throw noise::Error("this is our own key");
    p.name = clean_name(str(hello, "name"));
    p.key = p.hs->remote();
    p.in = p.hs->receiver(), p.out = p.hs->sender();
    p.nonce = secrets::random_bytes(kNonce);
    return p.out.seal(commitment(p.hs->hash(), p.nonce));
  }
  if (step == 3) {
    const std::string theirs = p.in.open(data);
    if (theirs.size() != kNonce) throw noise::Error("damaged message");
    p.number = pairing_number(p, theirs);
    p.state = "compare";
    p.until = Clock::now() + minutes(5);
    return p.out.seal(p.nonce);
  }
  const std::string word = p.in.open(data);
  if (word != "yes") {
    p.state = "failed", p.error = "declined";
    return p.out.seal("no");
  }
  p.other_confirmed = true;
  if (p.confirmed) finish_pairing();
  return p.out.seal(p.confirmed ? "yes" : "wait");
}

// Both said yes. Caller holds the lock.
void Sync::finish_pairing() {
  Pairing& p = *pairing_;
  if (p.state == "done") return;
  Peer n{id_of(p.key), p.name, p.key, p.url, true, now_ms()};
  if (const auto old = peer(n.id); old && n.url.empty()) n.url = old->url;  // connected once more
  save_peer(n);
  live_[n.id] = {};
  live_[n.id].wanted = !n.url.empty();
  p.peer = n.id;
  p.state = "done";
  wake_.notify_all();
}

void Sync::connect(const std::string& address) {
  std::string url;
  try {
    url = net::clean_url(address);
  } catch (const std::invalid_argument&) {
    throw Refused(400, "address");
  }
  std::lock_guard one(connect_mu_);
  Pairing p;
  p.initiator = true;
  p.url = url;
  p.hs = std::make_unique<noise::Handshake>(noise::Handshake::XX, true, kPairing, own_);
  auto send = [&](int step, const std::string& data) {
    net::Answer a;
    try {
      a = net::post(url + "/api/sync/pair", dump({{"pair", p.id}, {"step", step}, {"data", secrets::base64_encode(data)}}), {}, 64 * 1024, stop_);
    } catch (const net::Unreachable& e) {
      std::cerr << "sync: " << e.what() << "\n";
      throw Refused(502, "unreachable");
    }
    const json j = json::parse(a.body, nullptr, false);
    if (a.status == 409) throw Refused(409, str(j, "error") == "busy" ? "busy" : "not_listening");
    if (a.status != 200 || !j.is_object()) throw Refused(502, "not_synapse");
    p.id = str(j, "pair");
    return secrets::base64_decode(str(j, "data"));
  };
  try {
    const json hello = parse(p.hs->read(send(1, p.hs->write())));
    if (hello.value("proto", json()) != kProtocol) throw Refused(409, "version");
    if (p.hs->remote() == own_.open) throw Refused(409, "self");
    p.name = clean_name(str(hello, "name"));
    p.key = p.hs->remote();
    const std::string last = p.hs->write(dump({{"name", own_name()}}));
    p.in = p.hs->receiver(), p.out = p.hs->sender();
    const std::string promised = p.in.open(send(2, last));
    p.nonce = secrets::random_bytes(kNonce);
    const std::string theirs = p.in.open(send(3, p.out.seal(p.nonce)));
    if (theirs.size() != kNonce || !secrets::equal(promised, commitment(p.hs->hash(), theirs))) throw noise::Error("commitment");
    p.number = pairing_number(p, theirs);
  } catch (const Refused&) {
    throw;
  } catch (const std::exception&) {
    throw Refused(502, "not_synapse");
  }
  p.state = "compare";
  p.until = Clock::now() + minutes(5);
  std::lock_guard lock(mu_);
  pairing_ = std::move(p);
}

void Sync::confirm(bool same) {
  std::lock_guard lock(mu_);
  if (!pairing_ || pairing_->state != "compare" || Clock::now() > pairing_->until) throw Refused(409, "nothing to confirm");
  Pairing& p = *pairing_;
  if (!same) {
    p.state = "failed", p.error = "different";
    return;
  }
  p.confirmed = true;
  p.state = "waiting";
  if (!p.initiator && p.other_confirmed) finish_pairing();
  wake_.notify_all();
}

// The side that connected asks whether the other person has confirmed, too.
void Sync::poll_pairing() {
  std::string url, id, data;
  {
    std::lock_guard lock(mu_);
    if (!pairing_) return;
    if (Clock::now() > pairing_->until && pairing_->state != "done" && pairing_->state != "failed") pairing_->state = "failed", pairing_->error = "timeout";
    if (!pairing_->initiator || pairing_->state != "waiting") return;
    url = pairing_->url, id = pairing_->id;
    data = pairing_->out.seal("yes");
  }
  std::string word, error;
  net::Answer a;
  try {
    a = net::post(url + "/api/sync/pair", dump({{"pair", id}, {"step", 4}, {"data", secrets::base64_encode(data)}}), {}, 64 * 1024, stop_);
  } catch (const net::Unreachable&) {
    error = "unreachable";
  }
  std::lock_guard lock(mu_);
  if (!pairing_ || pairing_->id != id || pairing_->state != "waiting") return;
  Pairing& p = *pairing_;
  if (error.empty()) {
    try {
      word = p.in.open(secrets::base64_decode(str(json::parse(a.body, nullptr, false), "data")));
    } catch (const std::exception&) {
      error = "declined";  // it stopped listening
    }
  }
  if (word == "yes") return finish_pairing();
  if (word == "wait") return;
  p.state = "failed", p.error = error.empty() ? "declined" : error;
}

// ---- sessions: the side that is called -------------------------------------------------------------

std::string Sync::open_session(const std::string& message) {
  noise::Handshake hs(noise::Handshake::IK, false, kSession, own_);
  try {
    hs.read(message);
  } catch (const noise::Error&) {
    throw Refused(403, "unknown device");
  }
  const std::string peer_id = id_of(hs.remote());
  if (!peer(peer_id)) throw Refused(403, "unknown device");
  auto s = std::make_shared<Session>();
  s->peer = peer_id;
  s->used = Clock::now();
  const std::string id = hex(secrets::random_bytes(16));
  const std::string answer = hs.write(dump({{"session", id}}));
  s->in = hs.receiver(), s->out = hs.sender();
  std::lock_guard lock(mu_);
  // A first message can be recorded and sent again. That opens a session nobody can use, so those only get
  // a little room and never push out one that is in use.
  int unproven = 0;
  for (auto it = sessions_.begin(); it != sessions_.end();) {
    const bool old = Clock::now() - it->second->used > (it->second->proven ? seconds(900) : seconds(30));
    if (!old && !it->second->proven) ++unproven;
    it = old ? sessions_.erase(it) : std::next(it);
  }
  if (unproven >= 32) throw Refused(429, "too many connections");
  sessions_[id] = s;
  return answer;
}

bool Sync::has_session(const std::string& id) {
  std::lock_guard lock(mu_);
  return sessions_.count(id) > 0;
}

std::string Sync::box(const std::string& id, const std::string& sealed) {
  std::shared_ptr<Session> s;
  {
    std::lock_guard lock(mu_);
    if (const auto it = sessions_.find(id); it != sessions_.end()) s = it->second;
  }
  if (!s || !peer(s->peer)) throw Refused(403, "unknown session");
  std::lock_guard one(s->mu);
  std::string text;
  try {
    noise::Cipher in = s->in;  // junk from somebody else must not disturb the session
    text = noise::open_long(in, sealed, kMaxBox);
    s->in = in;
  } catch (const noise::Error&) {
    throw Refused(403, "damaged message");
  }
  {
    std::lock_guard lock(mu_);
    s->proven = true;
    s->used = Clock::now();
  }
  json answer;
  try {
    std::lock_guard writing(server_mu_);
    answer = handle(*s, parse(text));
  } catch (const std::invalid_argument& e) {
    answer = {{"error", "invalid"}, {"why", e.what()}};
  } catch (const json::exception& e) {
    answer = {{"error", "invalid"}, {"why", e.what()}};
  } catch (const std::exception& e) {
    std::cerr << "sync: " << e.what() << "\n";
    answer = {{"error", "failed"}, {"why", e.what()}};
  }
  return noise::seal_long(s->out, dump(answer));
}

json Sync::handle(Session& s, const json& q) {
  const std::string op = str(q, "op");
  if (op == "hello") {
    apply_.see_canvases();
    if (auto p = peer(s.peer); p && !str(q, "name").empty() && p->name != clean_name(str(q, "name"))) {
      // only the name: a partner that is being removed right now must not come back
      file_.update_existing("/peers/" + p->id, {{"name", clean_name(str(q, "name"))}});
    }
    const auto link = store_.link(s.peer);
    const bool linked = link && link->vault == str(q, "vault");
    if (linked && link->epoch != str(q, "epoch")) {  // a backup was put back there: it needs everything again
      store_.forget(s.peer, true);
      SyncLink l = *link;
      l.epoch = str(q, "epoch");
      store_.set_link(s.peer, l);
    }
    const int64_t seq = store_.last_seq();
    saw(seq);
    return {{"proto", kProtocol}, {"name", own_name()}, {"vault", store_.vault()}, {"epoch", epoch()}, {"seq", seq}, {"notes", store_.count_notes()}, {"canvases", store_.count_canvases()}, {"linked", linked}, {"unlike", true}};
  }
  if (op == "begin") {
    const std::string vault = str(q, "vault"), their_epoch = str(q, "epoch");
    if (!is_uid(vault) || their_epoch.size() != 16) throw std::invalid_argument("invalid vault");
    const auto link = store_.link(s.peer);
    if (!link || link->vault != vault) backup();
    store_.forget(s.peer);
    store_.set_link(s.peer, {vault, their_epoch, 0, 0, 0, now_ms(), 0});
    return {{"ok", true}};
  }
  auto link = store_.link(s.peer);
  if (!link) throw std::invalid_argument("not connected yet");
  if (op == "study") return opt_.study(q.value("study", json()));
  if (op == "done") {
    link->last_at = now_ms();
    store_.set_link(s.peer, *link);
    store_.tidy();
    saw(store_.last_seq());
    return {{"ok", true}};
  }
  return apply_.answer(s.peer, q);
}

void Sync::backup() {
  std::error_code ec;
  fs::create_directories(opt_.backups, ec);
  std::vector<fs::path> old;
  for (fs::directory_iterator it(opt_.backups, ec), end; !ec && it != end; it.increment(ec))
    if (it->path().extension() == ".db") old.push_back(it->path());
  std::sort(old.begin(), old.end());
  for (size_t i = 0; i + 2 < old.size(); ++i) fs::remove(old[i], ec);
  store_.backup(paths::str(opt_.backups / ("before-sync-" + std::to_string(now_ms()) + ".db")));
}

// ---- rounds: the side that calls ----------------------------------------------------------------------

class Sync::Line {
 public:
  Line(const Peer& p, const noise::KeyPair& own, const std::atomic<bool>& stop) : url_(p.url), stop_(stop) {
    noise::Handshake hs(noise::Handshake::IK, true, kSession, own, p.key);
    const auto a = net::post(url_ + "/api/sync/open", hs.write(), {}, 64 * 1024, stop);
    if (a.status == 403) {
      // said by the partner, or by something else that answers at this address
      throw Problem(str(json::parse(a.body, nullptr, false), "error") == "unknown device" ? "removed" : "not_synapse");
    }
    if (a.status == 429 || a.status >= 500) throw net::Unreachable("the other device is busy");
    if (a.status != 200) throw Problem("not_synapse");
    try {
      session_ = str(parse(hs.read(a.body)), "session");
    } catch (const std::exception&) {
      throw Problem("not_synapse");  // or not the device it was
    }
    in_ = hs.receiver(), out_ = hs.sender();
  }

  json ask(const json& q) {
    const auto a = net::post(url_ + "/api/sync/box", noise::seal_long(out_, dump(q)), {{"X-Synapse-Session", session_}}, kMaxAnswer, stop_);
    if (a.status == 413) throw Problem("proxy");  // Synapse itself accepts everything that is sent here
    if (a.status != 200) throw net::Unreachable("connection lost (" + std::to_string(a.status) + ")");
    json j;
    try {
      j = parse(noise::open_long(in_, a.body, kMaxAnswer));
    } catch (const std::exception&) {
      throw net::Unreachable("damaged answer");
    }
    if (j.contains("error")) throw std::runtime_error("the other device: " + str(j, "error") + " " + str(j, "why"));
    return j;
  }

 private:
  std::string url_, session_;
  const std::atomic<bool>& stop_;
  noise::Cipher in_, out_;
};

void Sync::run_round(const Peer& p, Line& line) {
  Live options;
  {
    std::lock_guard lock(mu_);
    options = live_[p.id];
    live_[p.id].begin = false, live_[p.id].deletions = 0, live_[p.id].manual = false;
  }
  apply_.see_canvases();
  const json hello = line.ask({{"op", "hello"}, {"name", own_name()}, {"vault", store_.vault()}, {"epoch", epoch()}});
  if (hello.value("proto", json()) != kProtocol) throw Problem("version");
  const std::string vault = str(hello, "vault"), their_epoch = str(hello, "epoch");
  const int64_t seq = num(hello, "seq"), theirs = num(hello, "notes");
  if (const std::string name = clean_name(str(hello, "name")); name != p.name)
    file_.update_existing("/peers/" + p.id, {{"name", name}});

  auto link = store_.link(p.id);
  const json begin = {{"op", "begin"}, {"vault", store_.vault()}, {"epoch", epoch()}};
  if (!link || link->vault != vault) {
    if (!options.begin) {
      return set_state(p.id, [&](Live& l) {
        l.state = "ask";
        l.ask = {{"here", store_.count_notes()}, {"there", theirs}, {"other_vault", link.has_value()}};
      });
    }
    backup();
    line.ask(begin);
    store_.forget(p.id);
    link = SyncLink{vault, their_epoch, 0, 0, 0, now_ms(), 0};
    store_.set_link(p.id, *link);
  } else if (link->epoch != their_epoch || hello["linked"] != true || seq < std::max(link->got_notes, link->got_rest)) {
    line.ask(begin);
    store_.forget(p.id, true);
    link = SyncLink{vault, their_epoch, 0, 0, 0, link->linked_at, link->last_at};
    store_.set_link(p.id, *link);
  }

  SyncApply::Partner partner;
  partner.id = p.id;
  partner.name = p.name;
  partner.ask = [&](const json& q) {
    if (stop_) throw net::Unreachable("closing");
    if (!peer(p.id)) throw Problem("removed");  // by the person here, a moment ago
    return line.ask(q);
  };
  partner.notes_before = store_.count_notes() + store_.count_canvases();
  partner.allow_deleted = options.deletions == 1;
  partner.keep_deleted = options.deletions == 2;

  // A folder that was emptied by mistake here must not empty the other device, and the other way round.
  auto too_many = [&](int64_t n, int64_t of) { return n >= SyncApply::kAskMin && n * SyncApply::kAskShare > of; };
  auto ask_delete = [&](const char* where, int64_t n, int64_t of) {
    set_state(p.id, [&](Live& l) { l.state = "ask_delete", l.ask = {{"where", where}, {"count", n}, {"of", of}}; });
  };
  if (link->got_notes > 0) {
    const int n = apply_.would_delete(p.id, partner.ask({{"op", "gone"}, {"after", link->got_notes}, {"until", seq}})["keys"]);
    if (!options.deletions && too_many(n, partner.notes_before)) return ask_delete("here", n, partner.notes_before);
  }
  const int64_t own_seq = store_.last_seq();
  const int64_t all_theirs = theirs + num(hello, "canvases");
  const auto deleted = apply_.deleted_here(p.id, link->sent, own_seq);
  if (!options.deletions && too_many(static_cast<int64_t>(deleted.size()), all_theirs)) return ask_delete("there", static_cast<int64_t>(deleted.size()), all_theirs);

  auto get = [&](const std::vector<std::string>& keys) {
    for (size_t at = 0; at < keys.size();) {
      const std::vector<std::string> some(keys.begin() + static_cast<std::ptrdiff_t>(at), keys.begin() + static_cast<std::ptrdiff_t>(std::min(keys.size(), at + 200)));
      const json items = partner.ask({{"op", "get"}, {"keys", some}})["items"];
      if (!items.is_array() || items.empty()) throw std::runtime_error("the other device sent nothing");
      for (const auto& i : items) apply_.take(partner, i);
      at += items.size();
    }
  };
  if (partner.keep_deleted) {
    for (const auto& k : deleted) store_.set_base(p.id, k, std::nullopt);
    get(deleted);
  }
  if (options.manual) {  // what could not be transferred gets another chance
    std::vector<std::string> keys;
    for (const auto& [k, _] : store_.problems(p.id)) keys.push_back(k), store_.set_todo(p.id, k, true);
    get(keys);
  }

  auto progress = [&](int done, int total) { set_state(p.id, [&](Live& l) { l.done = done, l.total = total; }); };
  auto pull = [&](const char* kind, int64_t after, bool save) {
    int done = 0;
    for (bool more = true; more;) {
      const json page = partner.ask({{"op", "pull"}, {"kind", kind}, {"after", after}, {"until", seq}});
      if (!page["items"].is_array()) throw std::runtime_error("invalid page");
      for (const auto& i : page["items"]) {
        apply_.take(partner, i);
        if (++done % 20 == 0) progress(done, static_cast<int>(std::max<int64_t>(done, link->got_notes ? 0 : theirs)));
      }
      const int64_t next = num(page, "next");
      more = page["more"] == true;
      if (more && next <= after) throw std::runtime_error("invalid page");
      after = std::min(next, seq);
      if (!save) continue;
      link->got_notes = after;
      store_.set_link(p.id, *link);
    }
  };
  const json own_folders = apply_.folders(link->sent, own_seq);
  pull("notes", link->got_notes, true);
  pull("rest", link->got_rest, false);
  const json their_folders = partner.ask({{"op", "folders"}, {"after", link->got_rest}, {"until", seq}});
  apply_.take_folders(their_folders);
  for (int64_t id : store_.resolve_links()) apply_.exported(id);
  link->got_rest = seq;
  store_.set_link(p.id, *link);

  const int64_t until = store_.last_seq();
  const int sent = apply_.send(partner, link->sent, until, progress);
  json mine = own_folders;
  mine["op"] = "set_folders";
  json drop = json::array();
  for (const auto& f : own_folders["drop"])
    if (std::find(their_folders["make"].begin(), their_folders["make"].end(), f) == their_folders["make"].end()) drop.push_back(f);
  mine["drop"] = drop;
  if (!mine["make"].empty() || !drop.empty()) partner.ask(mine);
  if (sent) partner.ask({{"op", "links"}});
  // an older version does not know them
  if (hello.value("unlike", json()) == true) apply_.take_unlike(partner.ask({{"op", "unlike"}, {"pairs", apply_.unlike()}})["pairs"]);
  // whoever changed them last: the partner decides and tells what holds
  opt_.study(partner.ask({{"op", "study"}, {"study", opt_.study(nullptr)}}));

  link->sent = until;
  link->last_at = now_ms();
  store_.set_link(p.id, *link);
  store_.tidy();
  saw(store_.last_seq());
  partner.ask({{"op", "done"}});
  set_state(p.id, [&](Live& l) { l.state = "idle", l.ask = nullptr; });
}

void Sync::round(const Peer& p) {
  set_state(p.id, [&](Live& l) {
    l.state = "syncing", l.done = l.total = 0, l.wanted = false, l.tried_at = now_ms();
  });
  std::string state, error;
  try {
    Line line(p, own_, stop_);
    run_round(p, line);
  } catch (const net::Unreachable& e) {
    state = "offline", error = e.what();
  } catch (const Problem& e) {
    state = "error", error = e.what();
  } catch (const SyncApply::TooManyDeleted&) {
    state = "error", error = "deleting";
  } catch (const std::exception& e) {
    std::cerr << "sync with " << p.name << ": " << e.what() << "\n";
    state = "error", error = std::string("failed: ") + e.what();
  }
  if (!peer(p.id)) {  // removed meanwhile: what the round still wrote about it goes, too
    store_.forget(p.id);
    std::lock_guard lock(mu_);
    live_.erase(p.id);
    return;
  }
  set_state(p.id, [&](Live& l) {
    if (state.empty()) {
      l.failures = 0, l.error.clear();
      l.next = Clock::now() + seconds(30);
      return;
    }
    l.state = state, l.error = error;
    // a device that is switched off is asked less and less often, up to every ten minutes
    l.next = Clock::now() + std::min<seconds>(seconds(30) * (1 << std::min(5, l.failures++)), minutes(10));
  });
}

void Sync::work() {
  int64_t seen = store_.last_seq();
  auto changed_at = Clock::now();
  std::map<std::string, int64_t> synced;
  std::unique_lock lock(mu_);
  while (!stop_) {
    wake_.wait_for(lock, std::chrono::milliseconds(1000));
    if (stop_) break;
    lock.unlock();
    try {
      poll_pairing();
      if (const int64_t seq = store_.last_seq(); seq != seen) seen = seq, changed_at = Clock::now();
      for (const auto& p : peers()) {
        if (p.url.empty() || stop_) continue;
        bool due;
        {
          std::lock_guard state(mu_);
          const Live& l = live_[p.id];
          const bool asking = l.state == "ask" || l.state == "ask_delete";
          const bool fresh = !l.failures && synced[p.id] != seen && Clock::now() - changed_at > seconds(3);  // the person stopped typing
          due = l.wanted || (p.automatic && !asking && (Clock::now() >= l.next || fresh));
        }
        if (!due) continue;
        const int64_t before = store_.last_seq();
        round(p);
        // what sync itself wrote is no reason for the next round
        synced[p.id] = seen = std::max(before, store_.last_seq());
      }
    } catch (const std::exception& e) {
      std::cerr << "sync: " << e.what() << "\n";
    }
    lock.lock();
  }
}

// ---- for the person at this computer --------------------------------------------------------------------

json Sync::status() {
  json list = json::array();
  for (const auto& p : peers()) {
    const auto link = store_.link(p.id);
    json problems = json::array();
    for (const auto& [key, why] : store_.problems(p.id)) {
      const SyncThing t = store_.read(key);
      const int64_t id = key.rfind("note:", 0) == 0 ? store_.note_id(key.substr(5)) : 0;
      problems.push_back({{"title", key.rfind("canvas:", 0) == 0 ? key.substr(7) : t.value.is_object() ? str(t.value, "title") : ""}, {"note", id ? json(id) : json(nullptr)}, {"why", why}});
    }
    Live l;
    {
      std::lock_guard lock(mu_);
      l = live_[p.id];
    }
    const size_t waiting = p.url.empty() || !link ? 0 : store_.changes(SyncStore::Kind::Notes, link->sent, INT64_MAX, 1000).size();
    list.push_back({{"id", p.id}, {"name", p.name}, {"url", p.url}, {"auto", p.automatic}, {"added", p.added}, {"state", l.wanted && !p.url.empty() ? "syncing" : l.state},  // asked for, about to start
                    {"error", l.error}, {"ask", l.ask},
                    {"done", l.done}, {"total", l.total}, {"last_at", link ? link->last_at : 0}, {"linked", link.has_value()}, {"waiting", waiting}, {"problems", problems}});
  }
  json pairing = nullptr;
  {
    std::lock_guard lock(mu_);
    if (pairing_)
      pairing = {{"state", pairing_->state}, {"error", pairing_->error}, {"name", pairing_->name}, {"number", pairing_->number},
                 {"peer", pairing_->peer}, {"started_here", pairing_->initiator},
                 {"seconds", std::max<int64_t>(0, std::chrono::duration_cast<seconds>(pairing_->until - Clock::now()).count())}};
  }
  return {{"name", own_name()}, {"notes", store_.count_notes()}, {"peers", list}, {"pairing", pairing}, {"conflicts", store_.conflicts().size() + canvas_copies().size()}};
}

void Sync::rename(const std::string& name) {
  if (name.empty() || name.size() > 200) throw Refused(400, "name");
  file_.update({{"name", clean_name(name)}});
}

void Sync::sync_now(const std::string& id) {
  const auto p = peer(id);
  if (!p || p->url.empty()) throw Refused(404, "unknown device");
  set_state(id, [](Live& l) { l.wanted = l.manual = true; });
  wake_.notify_all();
}

void Sync::begin(const std::string& id) {
  if (const auto p = peer(id); !p || p->url.empty()) throw Refused(404, "unknown device");
  set_state(id, [](Live& l) { l.wanted = l.begin = true, l.state = "syncing"; });
  wake_.notify_all();
}

void Sync::deletions(const std::string& id, bool carry_out) {
  if (const auto p = peer(id); !p || p->url.empty()) throw Refused(404, "unknown device");
  set_state(id, [&](Live& l) { l.wanted = true, l.deletions = carry_out ? 1 : 2, l.state = "syncing"; });
  wake_.notify_all();
}

void Sync::change(const std::string& id, const json& body) {
  auto p = peer(id);
  if (!p) throw Refused(404, "unknown device");
  if (body.contains("auto")) {
    if (!body["auto"].is_boolean()) throw Refused(400, "auto must be true or false");
    p->automatic = body["auto"];
  }
  if (body.contains("url")) {
    if (p->url.empty()) throw Refused(409, "the other device connects to this one");
    try {
      p->url = net::clean_url(str(body, "url"));
    } catch (const std::invalid_argument&) {
      throw Refused(400, "address");
    }
    set_state(id, [](Live& l) { l.wanted = true, l.failures = 0; });
  }
  save_peer(*p);
  wake_.notify_all();
}

void Sync::remove(const std::string& id) {
  if (!peer(id)) throw Refused(404, "unknown device");
  file_.update({{"peers", {{id, nullptr}}}});
  store_.forget(id);
  std::lock_guard lock(mu_);
  live_.erase(id);
  for (auto it = sessions_.begin(); it != sessions_.end();) it = it->second->peer == id ? sessions_.erase(it) : std::next(it);
}

std::vector<std::string> Sync::canvas_copies() {
  auto out = store_.canvas_copies();
  // one that was renamed or deleted has been dealt with
  std::erase_if(out, [&](const std::string& path) {
    if (!opt_.canvases || !opt_.canvases->missing(path)) return false;
    store_.unmark_canvas(path);
    return true;
  });
  return out;
}

json Sync::conflicts() {
  json out = json::array();
  for (const auto& n : store_.conflicts()) out.push_back({{"id", n.id}, {"title", n.title}, {"path", n.path}, {"updated_at", n.updated_at}, {"second", store_.is_copy(n.id)}});
  for (const auto& path : canvas_copies()) out.push_back({{"id", 0}, {"canvas", path}, {"title", path.substr(path.rfind('/') + 1)}, {"path", path}, {"second", true}});
  return out;
}

void Sync::resolved(int64_t note_id) { store_.unmark_copy(note_id); }
void Sync::resolved_canvas(const std::string& path) { store_.unmark_canvas(path); }
