#include "server.hpp"

#include <httplib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <json.hpp>
#include <set>
#include <sstream>
#include <thread>

#include "access.hpp"
#include "ask.hpp"
#include "backups.hpp"
#include "brain.hpp"
#include "canvas_files.hpp"
#include "fields.hpp"
#include "gzip.hpp"
#include "headers.hpp"
#include "markdown.hpp"
#include "mcp.hpp"
#include "models.hpp"
#include "note_store.hpp"
#include "offline.hpp"
#include "passages.hpp"
#include "pdf_notes.hpp"
#include "scans.hpp"
#include "public_page.hpp"
#include "save_file.hpp"
#include "semantic_index.hpp"
#include "service.hpp"
#include "sha256.hpp"
#include "ai.hpp"
#include "secrets.hpp"
#include "settings.hpp"
#include "shares.hpp"
#include "sync.hpp"
#include "vault.hpp"
#include "version.hpp"
#include "wiki.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

#if defined(_WIN32)
constexpr const char* kPlatform = "windows";
#elif defined(__APPLE__)
constexpr const char* kPlatform = "macos";
#else
constexpr const char* kPlatform = "linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
constexpr const char* kArch = "arm64";
#else
constexpr const char* kArch = "x64";
#endif

void send_json(httplib::Response& res, const json& body, int status = 200) {
  res.status = status;
  // names in a request may be invalid UTF-8 and end up in an error message; never throw for that
  res.set_content(body.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");
}

int64_t path_id(const httplib::Request& req, size_t group = 1) { return std::stoll(req.matches[group]); }

// Brackets inside each other, not counting those in strings. Walking JSON is recursive, so a body
// nested a million times would run off the end of the stack.
bool nested_too_deeply(const std::string& text) {
  constexpr int kMax = 200;  // notes themselves may have 100, see service.cpp
  int depth = 0;
  bool in_string = false;
  for (size_t i = 0; i < text.size(); i++) {
    const char c = text[i];
    if (in_string) {
      if (c == '\\') i++;
      else if (c == '"') in_string = false;
    } else if (c == '"') in_string = true;
    else if (c == '[' || c == '{') {
      if (++depth > kMax) return true;
    } else if (c == ']' || c == '}') depth--;
  }
  return false;
}

json parse_body(const httplib::Request& req) {
  if (nested_too_deeply(req.body)) throw ServiceError(400, "JSON is nested too deeply");
  auto body = json::parse(req.body, nullptr, false);
  if (body.is_discarded() || !body.is_object()) throw ServiceError(400, "invalid JSON");
  return body;
}

// {"title", "content"} – content may be TipTap JSON (string or object) or
// plain text; {"markdown"} is accepted instead of content.
void note_fields(const json& body, std::string& title, std::string& content, bool& is_markdown) {
  if (body.contains("folder") && !body["folder"].is_string()) throw ServiceError(400, "folder must be a string");
  title = body.value("title", "");
  is_markdown = body.contains("markdown");
  const json& c = is_markdown ? body["markdown"] : body.value("content", json(""));
  content = c.is_string() ? c.get<std::string>() : c.dump();
}

std::unique_ptr<Embedder> load_embedder(const std::string& dir) {
  if (dir.empty()) {
    std::cout << "semantic links disabled (set SYNAPSE_MODEL to a model directory)\n";
    return nullptr;
  }
  try {
    return std::make_unique<Embedder>(dir);
  } catch (const std::exception& e) {
    std::cerr << "cannot load model from " << dir << ": " << e.what() << "\n";
    return nullptr;
  }
}

// "Example.com:8080" / "[::1]:8080" → lower-case host without the port.
std::string host_only(std::string h) {
  for (auto& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (!h.empty() && h[0] == '[') {
    size_t close = h.find(']');
    return close == std::string::npos ? h : h.substr(0, close + 1);
  }
  size_t colon = h.rfind(':');
  return colon == std::string::npos ? h : h.substr(0, colon);
}

// Host names this server answers to. Loopback names always; more via
// SYNAPSE_ALLOWED_HOSTS="notes.example.com,192.168.1.20" ("*" = any).
// Checking the Host header stops DNS-rebinding, checking Origin stops other
// websites from calling the API of a server running on localhost.
struct HostPolicy {
  std::set<std::string> allowed{"localhost", "127.0.0.1", "[::1]"};
  bool any = false;

  explicit HostPolicy(const std::string& extra) {
    std::stringstream ss(extra);
    std::string h;
    while (std::getline(ss, h, ',')) {
      h.erase(0, h.find_first_not_of(" \t"));
      h.erase(h.find_last_not_of(" \t") + 1);
      if (h == "*") any = true;
      else if (!h.empty()) allowed.insert(host_only(h));
    }
  }

  bool host_ok(const std::string& host) const { return any || allowed.count(host_only(host)) > 0; }

  // "https://notes.example.com:8443" → allowed if its host is one of ours
  bool origin_ok(const std::string& origin) const {
    size_t scheme = origin.find("://");
    if (scheme == std::string::npos) return false;  // "null" and other opaque origins
    return host_ok(origin.substr(scheme + 3));
  }
};

// Notes and lists shrink to a fifth, which counts on the way to a phone. Not on the computer itself, and not where a
// secret is told: the size of a compressed answer says something about what is in it.
void compress_answer(const httplib::Request& req, httplib::Response& res) {
  const std::string& p = req.path;
  if (res.status != 200 || res.body.size() < 1400 || req.method != "GET" || p.rfind("/api/", 0) != 0) return;
  if (p.rfind("/api/auth", 0) == 0 || p.rfind("/api/access", 0) == 0 || p.rfind("/api/peers", 0) == 0 || p.rfind("/api/sync", 0) == 0) return;
  if (res.get_header_value("Content-Type") != "application/json" || res.has_header("Content-Encoding")) return;
  if (req.has_header("Range") || req.get_header_value("Accept-Encoding").find("gzip") == std::string::npos) return;
  const std::string host = host_only(req.get_header_value("Host"));
  if (host == "localhost" || host == "127.0.0.1" || host == "[::1]") return;
  std::string small = gzip(res.body);
  if (small.empty()) return;
  res.body = std::move(small);
  res.headers.erase("Content-Length");
  res.set_header("Content-Length", std::to_string(res.body.size()));
  res.set_header("Content-Encoding", "gzip");
  res.set_header("Vary", "Accept-Encoding");
}

// The same routes on two servers: the usual one and the one for paired devices.
struct Routes {
  httplib::Server &a, &b;
  template <class H> void Get(const std::string& p, H h) { a.Get(p, h), b.Get(p, h); }
  template <class H> void Post(const std::string& p, H h) { a.Post(p, h), b.Post(p, h); }
  template <class H> void Put(const std::string& p, H h) { a.Put(p, h), b.Put(p, h); }
  template <class H> void Delete(const std::string& p, H h) { a.Delete(p, h), b.Delete(p, h); }
  template <class H> void Options(const std::string& p, H h) { a.Options(p, h), b.Options(p, h); }
  void set_mount_point(const std::string& p, const std::string& dir) { a.set_mount_point(p, dir), b.set_mount_point(p, dir); }
};

constexpr const char* kCookie = "synapse_session";
constexpr const char* kKnownCookie = "synapse_known";  // see Access::login

std::string cookie(const httplib::Request& req, const char* name) {
  std::stringstream ss(req.get_header_value("Cookie"));
  const std::string prefix = std::string(name) + "=";
  for (std::string part; std::getline(ss, part, ';');) {
    part.erase(0, part.find_first_not_of(' '));
    if (part.rfind(prefix, 0) == 0) return part.substr(prefix.size());
  }
  return "";
}

// The token of a request: "Authorization: Bearer …" (programs) or the session cookie (browsers).
std::string token_of(const httplib::Request& req) {
  const std::string auth = req.get_header_value("Authorization");
  if (auth.rfind("Bearer ", 0) == 0) return auth.substr(7);
  return cookie(req, kCookie);
}

void set_cookie(const httplib::Request& req, httplib::Response& res, const char* name, const std::string& value, const char* path) {
  std::string c = std::string(name) + "=" + value + "; Path=" + path + "; HttpOnly; SameSite=Strict; Max-Age=" + (value.empty() ? "0" : "31536000");
  if (came_through_https(req)) c += "; Secure";
  res.set_header("Set-Cookie", c);
}

void set_session(const httplib::Request& req, httplib::Response& res, const std::string& token) { set_cookie(req, res, kCookie, token, "/"); }

// What the login page needs before anyone is logged in. A list of what is public, not of what is
// protected: anything unexpected stays closed.
bool is_public(const httplib::Request& req) {
  const std::string& p = req.path;
  if (req.method == "OPTIONS" || p.rfind("/api/auth/", 0) == 0) return true;
  // device sync proves who is calling with keys of its own; a login does not count there (sync.hpp)
  if (p.rfind("/api/sync/", 0) == 0) return true;
  if (req.method != "GET" && req.method != "HEAD") return false;
  if (p == "/" || p == "/index.html" || p == "/manifest.webmanifest" || p == "/manifest-share.webmanifest" || p == "/sw.js" || p == "/favicon.ico" || p.rfind("/assets/", 0) == 0) return true;
  return p == "/apple-touch-icon.png" || p == "/icon-192.png" || p == "/icon-512.png" || p == "/icon-maskable.png";
}

// Things only the computer itself may do, not a device that is merely connected to it: they
// reach beyond the notes (other folders, the AI key, letting in more devices).
bool only_local(const httplib::Request& req) {
  const std::string& p = req.path;
  if (p.rfind("/api/peers", 0) == 0) return true;  // which devices sync, and with whom
  if (p.rfind("/api/backups", 0) == 0) return true;
  if (p.rfind("/api/access", 0) == 0 || p.rfind("/api/fs/", 0) == 0 || p.rfind("/mcp", 0) == 0) return true;
  // a device may have a page read, but not download, remove or switch the text recognition
  if (p.rfind("/api/ocr", 0) == 0 && p != "/api/ocr/page" && req.method != "GET") return true;
  // what is made public, and files outside the vault
  if (p.rfind("/api/shares", 0) == 0 || p.rfind("/api/save-file", 0) == 0) return true;
  return p.rfind("/api/semantic/models", 0) == 0 && req.method != "GET";
}

// Folder the user may pick as a vault: absolute, created if missing, and not
// something as broad as the home folder or a drive root.
fs::path checked_vault(const std::string& raw) {
  std::string s = raw;
  s.erase(0, s.find_first_not_of(" \t"));
  s.erase(s.find_last_not_of(" \t") + 1);
  if (s.empty()) throw ServiceError(400, "vault path is empty");
  fs::path p = paths::expand(s).lexically_normal();
  if (!p.is_absolute()) throw ServiceError(400, "please give a full path (e.g. ~/Documents/Notes)");
  if (!p.has_filename() && p.has_parent_path() && p != p.root_path()) p = p.parent_path();  // "…/Notes/" → "…/Notes"
  if (p == p.root_path() || p == paths::home() || p == paths::home().parent_path())
    throw ServiceError(400, "choose a dedicated folder, not the home folder or a drive");
  std::error_code ec;
  fs::create_directories(p, ec);
  if (ec || !fs::is_directory(p)) throw ServiceError(400, "cannot use this folder: " + (ec ? ec.message() : paths::str(p)));
  return p;
}

std::string str(const json& j, const char* key) {
  return j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : "";
}

Service::StudyOptions study_from(const json& s) {
  Service::StudyOptions o;
  json st = s.value("study", json::object());
  if (!st.is_object()) return o;
  if (st.contains("new_cards_per_day") && st["new_cards_per_day"].is_number())
    o.new_cards_per_day = st["new_cards_per_day"].get<int>();
  if (st.contains("desired_retention") && st["desired_retention"].is_number())
    o.desired_retention = st["desired_retention"].get<double>();
  return o;
}

json notes_json(const Service::NoteOptions& o) {
  return {{"daily_folder", o.daily_folder}, {"daily_template", o.daily_template}, {"template_folder", o.template_folder}};
}

// `j` holds what is to be changed in `o`.
Service::NoteOptions notes_from(const json& j, Service::NoteOptions o) {
  if (!j.is_object()) return o;
  if (j.contains("daily_folder")) o.daily_folder = str(j, "daily_folder");
  if (j.contains("daily_template")) o.daily_template = str(j, "daily_template");
  if (j.contains("template_folder")) o.template_folder = str(j, "template_folder");
  return o;
}

}  // namespace

SynapseServer::SynapseServer(ServerOptions opts) : opts_(std::move(opts)) {}
SynapseServer::~SynapseServer() = default;

bool SynapseServer::run() {
  for (;;) {
    bool restart = false;
    if (!serve_once(restart)) return false;
    if (!restart) return true;
    std::cout << "restarting" << std::endl;
  }
}

void SynapseServer::stop() {
  std::lock_guard lock(mu_);
  stopping_ = true;
  if (current_) current_->stop();
  cv_.notify_all();
}

void SynapseServer::request_restart() {
  std::lock_guard lock(mu_);
  restarting_ = true;
  if (current_) current_->stop();
}

int SynapseServer::wait_until_ready() {
  std::unique_lock lock(mu_);
  cv_.wait(lock, [&] { return bound_port_ != 0 || stopping_; });
  return bound_port_ > 0 ? bound_port_ : -1;
}

bool SynapseServer::serve_once(bool& restart) {
  Settings settings(opts_.settings_file);
  const fs::path config_dir = opts_.settings_file.parent_path();
  // Keys saved by 0.2 and earlier were plain text: encrypt them now.
  {
    json s = settings.get();
    if (s.contains("ai") && s["ai"].is_object() && s["ai"].contains("key") && s["ai"]["key"].is_string()) {
      std::string key = s["ai"]["key"];
      if (!key.empty() && !secrets::is_sealed(key)) {
        try {
          settings.update({{"ai", {{"key", secrets::seal(key, config_dir)}, {"key_hint", key.size() > 8 ? key.substr(key.size() - 4) : ""}}}});
        } catch (const std::exception& e) {
          std::cerr << "could not encrypt the saved AI key: " << e.what() << "\n";
        }
      }
    }
  }
  const json initial = settings.get();

  // Vault + database: explicit options win. Otherwise the vault comes from the
  // settings and its database lives inside it (<vault>/.synapse/synapse.db,
  // hidden from the vault scan), so a vault folder is self-contained.
  const bool locked = !opts_.vault.empty() || !opts_.db.empty();
  fs::path vault_dir = !opts_.vault.empty() ? paths::from(opts_.vault) : opts_.default_vault;
  if (!locked && initial.contains("vault") && initial["vault"].is_string()) {
    fs::path wanted = paths::expand(initial["vault"].get<std::string>());
    std::error_code ec;
    fs::create_directories(wanted, ec);
    if (fs::is_directory(wanted, ec)) vault_dir = wanted;
    else std::cerr << "vault " << wanted << " is not available, using " << vault_dir << "\n";
  }
  std::string db_path = opts_.db;
  if (db_path.empty()) {
    fs::path dir = vault_dir / ".synapse";
    std::error_code ec;
    fs::create_directories(dir, ec);
    db_path = paths::str(dir / "synapse.db");
  }

  Backups backups(config_dir, paths::from(db_path), vault_dir);
  if (db_path != ":memory:") backups.before_open();
  NoteStore store(db_path);
  // "Similar notes" model: the shipped one, or a larger one the user downloaded in the settings
  ModelManager models(config_dir / "models", opts_.model_dir);
  std::string active_model = "builtin";
  if (initial.contains("semantic") && initial["semantic"].is_object())
    if (std::string id = initial["semantic"].value("model", ""); !id.empty() && !models.dir_of(id).empty()) active_model = id;
  std::mutex model_mu;  // guards active_model
  SemanticIndex semantic(store, load_embedder(models.dir_of(active_model)));
  Scans scans(store, paths::str(paths::from(db_path).replace_extension(".ocr.db")), vault_dir / "attachments", config_dir / "models" / "ocr");
  PassageIndex passages(store, semantic, paths::str(paths::from(db_path).replace_extension(".sources.db")), vault_dir / "attachments",
                        [&](const std::string& src) { return scans.image_text(src); });
  scans.on_text = [&](const std::string& name, int page, const std::string& text) {
    if (page > 0) passages.set_page_text(name, page, text);
    else
      for (int64_t id : store.containing(name)) passages.note_changed(id);
  };
  {
    // PDFs read by an earlier version: which of their pages are scans was not kept
    std::vector<std::string> again;
    for (const auto& p : passages.pdfs())
      if (p.empty_pages > 0 && !scans.knows(p.name)) again.push_back(p.name);
    passages.read_again(again);
  }
  semantic.set_listener([&](int64_t id) { passages.note_changed(id); }, [&](int64_t id) { passages.note_removed(id); });
  Vault vault(
      store, vault_dir, [&](int64_t id) { semantic.note_changed(id); }, [&](int64_t id) { semantic.note_removed(id); });
  CanvasFiles canvases(vault_dir);
  vault.on_moved = [&](const std::string& from, const std::string& to) { canvases.follow(from, to); };
  vault.start();
  Service svc(store, semantic, vault);
  svc.set_study_options(study_from(initial));
  try {
    svc.set_note_options(notes_from(initial.value("notes", json::object()), {}));
  } catch (const std::exception& e) {
    std::cerr << "ignoring the folders for daily notes and templates: " << e.what() << "\n";
    svc.set_note_options({});
  }
  svc.on_note_options = [&](const Service::NoteOptions& o) { settings.update({{"notes", notes_json(o)}}); };
  McpServer mcp(svc);
  Ask ask(store, passages, semantic, paths::str(paths::from(db_path).replace_extension(".chats.db")), &scans);
  PdfNotes pdf_notes(
      store, svc,
      [&](const std::string& name) {
        std::error_code ec;
        const auto link = parse_file_link(file_url(name));  // a plain file name, nothing that leads elsewhere
        return link && fold_case(name).ends_with(".pdf") && fs::is_regular_file(vault_dir / "attachments" / paths::from(name), ec);
      },
      [&](const std::string& name) {
        for (const auto& p : passages.pdfs())
          if (p.name == name) return p.title;
        return name;
      });
  ask.add_tools(mcp);
  Brain brain(store, vault, svc, paths::str(paths::from(db_path).replace_extension(".brain.db")));
  Wiki wiki(store, passages, svc, ask, paths::str(paths::from(db_path).replace_extension(".wiki.db")));
  svc.on_folder_moved = [&](const std::string& from, const std::string& to) {
    brain.follow_folder(from, to);
    wiki.follow_folder(from, to);
  };

  // Access from other devices: with a password (own server) or, for a Synapse that only listens
  // on this computer, through a second port that nothing gets past without a paired device.
  Access access(config_dir / "access.json", opts_.desktop ? "" : opts_.password);
  const bool lan_available = opts_.host == "127.0.0.1" || opts_.host == "localhost" || opts_.host == "::1";
  const bool password_available = !opts_.desktop;
  std::atomic<int> lan_port{0};  // 0 = off
  std::atomic<bool> login_required{password_available && (access.has_password() || access.damaged())};
  const std::string own_token = password_available ? local_token(config_dir, true) : "";
  // Published pages: only on a server with a password, never through the port for paired devices.
  Shares shares(paths::str(paths::from(db_path).replace_extension(".shares.db")), [&](int64_t id) { return store.uid(id); }, [&](const std::string& uid) { return store.id_of(uid); });

  // Keeping this copy and another one up to date
  std::mutex study_mu;
  Sync::Options sync_opts;
  sync_opts.config_dir = config_dir;
  sync_opts.backups = paths::from(db_path).parent_path() / "before-sync";
  sync_opts.study = [&](const json& theirs) {
    std::lock_guard lock(study_mu);
    const json saved = settings.get().value("study", json::object());
    const int64_t at = saved.is_object() && saved.contains("at") && saved["at"].is_number_integer() ? saved["at"].get<int64_t>() : 0;
    if (theirs.is_object() && theirs.contains("at") && theirs["at"].is_number_integer() && std::min(theirs["at"].get<int64_t>(), now_ms()) > at) {
      svc.set_study_options(study_from({{"study", theirs}}));
      const auto o = svc.study_options();  // clamped
      settings.update({{"study", {{"new_cards_per_day", o.new_cards_per_day}, {"desired_retention", o.desired_retention}, {"at", std::min(theirs["at"].get<int64_t>(), now_ms())}}}});
    }
    const auto o = svc.study_options();
    const json now = settings.get().value("study", json::object());
    return json{{"new_cards_per_day", o.new_cards_per_day}, {"desired_retention", o.desired_retention}, {"at", now.is_object() ? now.value("at", json(0)) : json(0)}};
  };
  sync_opts.canvases = &canvases;
  sync_opts.uid_changed = [&](const std::string& from, const std::string& to) {
    shares.follow_uid(from, to);
    wiki.follow_uid(from, to);
  };
  Sync sync(svc, store, sync_opts);
  Offline offline(svc, store, sync.store(), brain);

  PublicPages pages(shares, [&] { return password_available && login_required && !access.damaged(); });
  auto is_remote = [&](const httplib::Request& req) { return lan_port > 0 && req.local_port == lan_port; };
  auto current_device = [&](const httplib::Request& req) {
    auto d = access.check(token_of(req));
    return d ? d->id : std::string();
  };
  // May use the notes, but not change who has access, the vault or the AI: paired devices and programs.
  auto limited = [&](const httplib::Request& req) {
    if (is_remote(req)) return true;
    if (!login_required) return false;
    auto d = access.check(token_of(req));
    return !d || !d->browser;
  };

  httplib::Server main_srv, lan_srv;
  // One worker per open request. Most of them only wait for somebody slow, so there may be many.
  for (auto* s : {&main_srv, &lan_srv}) s->new_task_queue = [] { return new httplib::ThreadPool(8, 128); };
  Routes srv{main_srv, lan_srv};
  // No SO_REUSEPORT (the default of the library): two running copies must not share this port.
  lan_srv.set_socket_options([](socket_t sock) {
#ifndef _WIN32
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#else
    (void)sock;
#endif
  });
  for (auto* s : {&main_srv, &lan_srv}) s->set_payload_max_length(25 * 1024 * 1024);
  const HostPolicy hosts(opts_.allowed_hosts);
  auto guard = [&](const httplib::Request& req, httplib::Response& res, bool remote) {
    auto deny = [&](const char* why, int status = 403) {
      send_json(res, {{"error", why}}, status);
      res.set_header("Connection", "close");  // the body was not read
      return httplib::Server::HandlerResponse::Handled;
    };
    // Visitors of published pages. They get an answer here and never reach a file or another route.
    if (!remote && PublicPages::owns(req.path)) return pages.answer(req, res) ? httplib::Server::HandlerResponse::Handled : httplib::Server::HandlerResponse::Unhandled;
    const bool login = remote || login_required;
    // Nobody is known yet at these addresses: do not let strangers fill the memory.
    if (req.path.rfind("/api/auth/", 0) == 0 && (req.has_header("Transfer-Encoding") || req.get_header_value_u64("Content-Length") > 16 * 1024))
      return deny("request too large", 413);
    if (req.path.rfind("/api/sync/", 0) == 0) {
      const bool box = req.path == "/api/sync/box";
      if (req.has_header("Origin")) return deny("not for web pages");
      if (req.has_header("Transfer-Encoding") || req.get_header_value_u64("Content-Length") > (box ? Sync::kMaxBox + 64 * 1024 : 16 * 1024))
        return deny("request too large", 413);
      if (box && !sync.has_session(req.get_header_value("X-Synapse-Session"))) return deny("unknown session");
    }
    // With a login any name is fine: another website's page has no session for it.
    if (!login && !hosts.host_ok(req.get_header_value("Host"))) return deny("host not allowed (set SYNAPSE_ALLOWED_HOSTS)");
    if (req.has_header("Origin")) {
      std::string origin = req.get_header_value("Origin");
      const size_t scheme = origin.find("://");
      const bool same = login && scheme != std::string::npos && origin.substr(scheme + 3) == req.get_header_value("Host");
      if (!same && (remote || !hosts.origin_ok(origin))) return deny("origin not allowed");
      // only our own origins may read responses (dev server on another port, reverse proxy)
      res.set_header("Access-Control-Allow-Origin", origin);
      res.set_header("Vary", "Origin");
      res.set_header("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      res.set_header("Access-Control-Allow-Headers", "Content-Type, Mcp-Session-Id, Mcp-Protocol-Version");
    }
    if (login && !is_public(req)) {
      const std::string token = token_of(req);
      const bool own = !remote && !own_token.empty() && secrets::equal(token, own_token);
      if (!own && !access.check(token)) {
        // health checks only need to know that the server is up
        if (req.path == "/api/status" && req.method == "GET") return deny("login required", 200);
        return deny("login required", 401);
      }
      const bool mcp_client = !remote && req.path == "/mcp";
      if (!mcp_client && limited(req) && only_local(req)) return deny("only possible on the computer itself");
    }
    return httplib::Server::HandlerResponse::Unhandled;
  };
  // The build puts a compressed copy (x.js.gz) next to the large files of the app: a third of the size on the way to a phone.
  auto compressed = [&](const httplib::Request& req, httplib::Response& res) {
    static const std::map<std::string, const char*> types = {{".js", "text/javascript"}, {".mjs", "text/javascript"}, {".css", "text/css"}, {".wasm", "application/wasm"}};
    const std::string prefix = "/assets/";
    if (opts_.static_dir.empty() || req.method != "GET" || req.has_header("Range") || req.path.rfind(prefix, 0) != 0) return false;
    if (req.get_header_value("Accept-Encoding").find("gzip") == std::string::npos) return false;
    const std::string name = req.path.substr(prefix.size());
    if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos) return false;
    const auto type = types.find(fs::path(name).extension().string());
    const fs::path file = paths::from(opts_.static_dir) / "assets" / (name + ".gz");
    std::error_code ec;
    if (type == types.end() || !fs::is_regular_file(file, ec)) return false;
    res.set_header("Content-Encoding", "gzip");
    res.set_header("Vary", "Accept-Encoding");
    res.set_file_content(paths::str(file), type->second);
    return true;
  };
  auto before = [&](const httplib::Request& req, httplib::Response& res, bool remote) {
    const auto answer = guard(req, res, remote);
    if (answer == httplib::Server::HandlerResponse::Handled) return answer;
    return compressed(req, res) ? httplib::Server::HandlerResponse::Handled : answer;
  };
  main_srv.set_pre_routing_handler([&](const httplib::Request& req, httplib::Response& res) { return before(req, res, false); });
  lan_srv.set_pre_routing_handler([&](const httplib::Request& req, httplib::Response& res) { return before(req, res, true); });
  // Where to look for new versions. Overridable for testing (SYNAPSE_UPDATE_FEED).
  const char* feed_env = std::getenv("SYNAPSE_UPDATE_FEED");
  const std::string update_feed = feed_env && *feed_env ? feed_env : "https://api.github.com/repos/moritzjh/Synapse/releases/latest";
  const ResponseHeaders headers(update_feed);
  for (auto* s : {&main_srv, &lan_srv}) s->set_post_routing_handler([&](const httplib::Request& req, httplib::Response& res) {
    headers.apply(req, res);
    compress_answer(req, res);
  });
  srv.Options(R"(/(api|mcp).*)", [](const httplib::Request&, httplib::Response& res) { res.status = 204; });

  auto on_error = [](const httplib::Request&, httplib::Response& res, std::exception_ptr ep) {
    try {
      std::rethrow_exception(ep);
    } catch (const ServiceError& e) {
      send_json(res, {{"error", e.what()}}, e.status);
    } catch (const Access::Denied& e) {
      send_json(res, {{"error", e.what()}}, e.status);
    } catch (const Sync::Refused& e) {
      send_json(res, {{"error", e.what()}}, e.status);
    } catch (const json::exception& e) {
      send_json(res, {{"error", std::string("invalid request: ") + e.what()}}, 400);  // wrong JSON types
    } catch (const std::invalid_argument&) {
      send_json(res, {{"error", "invalid number"}}, 400);
    } catch (const std::out_of_range&) {
      send_json(res, {{"error", "number out of range"}}, 400);
    } catch (const std::exception& e) {
      send_json(res, {{"error", e.what()}}, 500);
    }
  };
  main_srv.set_exception_handler(on_error);
  lan_srv.set_exception_handler(on_error);

  using Req = const httplib::Request&;
  using Res = httplib::Response&;

  srv.Get("/api/status", [&](Req, Res res) {
    json s = svc.status();
    s["version"] = SYNAPSE_VERSION;
    send_json(res, s);
  });

  // Asked every few seconds by every open window: only when the answer is another one, it asks for the rest.
  const std::string this_run = std::to_string(now_ms());
  srv.Get("/api/state", [&](Req, Res res) {
    send_json(res, {{"state", this_run + "-" + std::to_string(store.changes()) + "-" + std::to_string(brain.changes()) + "-" + std::to_string(vault.files_version())}});
  });

  // ---- settings ----
  auto view = [&] {
    json s = settings.get();
    json ai = s.value("ai", json::object());
    if (!ai.is_object()) ai = json::object();
    json saved = json::array();  // other providers with a key, to change over with one click
    if (ai.contains("saved") && ai["saved"].is_object())
      for (const auto& [provider, a] : ai["saved"].items())
        if (a.is_object() && !str(a, "key").empty()) saved.push_back({{"provider", provider}, {"key_hint", str(a, "key_hint")}});
    auto study = svc.study_options();
    return json{
        {"version", SYNAPSE_VERSION},
        {"desktop", opts_.desktop},
        {"vault",
         {{"path", paths::str(fs::absolute(vault_dir))}, {"locked", locked}, {"recent", s.value("recent_vaults", json::array())}}},
        {"study", {{"new_cards_per_day", study.new_cards_per_day}, {"desired_retention", study.desired_retention}}},
        {"notes", notes_json(svc.note_options())},
        // the key itself never leaves the server, only whether one is saved
        {"ai",
         {{"provider", str(ai, "provider")},
          {"base_url", str(ai, "base_url")},
          {"model", str(ai, "model")},
          {"has_key", !str(ai, "key").empty()},
          {"key_hint", str(ai, "key_hint")},
          {"saved", saved}}},
        {"update",
         {{"install", opts_.install},
          {"platform", kPlatform},
          {"arch", kArch},
          {"feed", update_feed},
          // on by default in the desktop app; servers only check when asked to
          {"auto_check", s.value("updates", json::object()).value("auto_check", opts_.desktop)}}},
        {"semantic", {{"enabled", semantic.enabled()}, {"model", semantic.model()}}},
        {"files", {{"settings", paths::str(opts_.settings_file)}, {"database", paths::str(fs::absolute(paths::from(db_path)))}}}};
  };
  // What this caller may see of it. Paired devices and programs have no use for paths on the computer.
  auto view_for = [&](Req req) {
    json s = view();
    s["remote"] = limited(req);
    if (limited(req)) {
      s.erase("vault");
      s.erase("files");
      s["ai"].erase("key_hint");
      s["ai"].erase("saved");
      s["ai"]["base_url"] = ai::without_login(s["ai"]["base_url"]);
    }
    return s;
  };
  srv.Get("/api/settings", [&](Req req, Res res) { send_json(res, view_for(req)); });
  // the response goes out first, then everything restarts on the same port
  auto restart_soon = [this] {
    std::thread([this] {
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      request_restart();
    }).detach();
  };
  srv.Put("/api/settings", [&](Req req, Res res) {
    json body = parse_body(req);
    if (limited(req))
      for (const auto& [key, _] : body.items())
        if (key != "study" && key != "notes") throw ServiceError(403, "only possible on the computer itself");
    json patch = json::object();
    bool switch_vault = false;
    if (body.contains("study")) {
      if (!body["study"].is_object()) throw ServiceError(400, "study must be an object");
      json st = {{"new_cards_per_day", svc.study_options().new_cards_per_day}, {"desired_retention", svc.study_options().desired_retention}};
      for (const char* k : {"new_cards_per_day", "desired_retention"})
        if (body["study"].contains(k)) {
          if (!body["study"][k].is_number()) throw ServiceError(400, std::string(k) + " must be a number");
          st[k] = body["study"][k];
        }
      svc.set_study_options(study_from({{"study", st}}));
      auto o = svc.study_options();  // clamped
      patch["study"] = {{"new_cards_per_day", o.new_cards_per_day}, {"desired_retention", o.desired_retention}, {"at", now_ms()}};
    }
    if (body.contains("notes")) {
      if (!body["notes"].is_object()) throw ServiceError(400, "notes must be an object");
      for (const auto& [k, v] : body["notes"].items())
        if (!v.is_string()) throw ServiceError(400, "notes." + k + " must be a string");
      const auto o = notes_from(body["notes"], svc.note_options());
      const auto templates = o.template_folder.empty() ? svc.template_folders() : std::vector<std::string>{Vault::clean_folder(o.template_folder)};
      for (const auto& f : templates)  // cards of daily notes would silently not be studied
        if (!f.empty() && (Vault::clean_folder(o.daily_folder) + "/").rfind(f + "/", 0) == 0)
          throw ServiceError(400, "daily notes cannot be kept in the templates folder");
      svc.set_note_options(o);  // saves them, too
    }
    if (body.contains("ai")) {
      const json& ai = body["ai"];
      if (ai.is_null()) {
        patch["ai"] = nullptr;
      } else {
        if (!ai.is_object()) throw ServiceError(400, "ai must be an object");
        json next = json::object(), restored = json::object();
        for (const char* k : {"provider", "base_url", "model", "key"}) {
          if (!ai.contains(k)) continue;
          if (!ai[k].is_string() || ai[k].get<std::string>().size() > 4000)
            throw ServiceError(400, std::string("ai.") + k + " must be a short string");
          next[k] = ai[k];
        }
        // Every provider has its own key: changing over puts the current one aside and takes the one saved for the
        // new provider, never one that belongs to somebody else.
        json now = settings.get().value("ai", json::object());
        if (!now.is_object()) now = json::object();
        if (const std::string from = str(now, "provider"), to = str(next, "provider"); next.contains("provider") && to != from) {
          json aside = json::object();
          if (!from.empty() && !str(now, "key").empty()) aside[from] = {{"key", now["key"]}, {"key_hint", str(now, "key_hint")}, {"base_url", str(now, "base_url")}, {"model", str(now, "model")}};
          const json all = now.value("saved", json::object());
          const json mine = all.is_object() && !to.empty() && all.contains(to) && all[to].is_object() ? all[to] : json::object();
          for (const char* k : {"base_url", "model"})
            if (str(next, k).empty()) next[k] = str(mine, k);
          if (str(next, "key").find_first_not_of(" \t\r\n") == std::string::npos) {
            next.erase("key");
            restored["key"] = str(mine, "key").empty() ? json(nullptr) : mine["key"];
            restored["key_hint"] = str(mine, "key").empty() ? json(nullptr) : json(str(mine, "key_hint"));
          }
          if (!to.empty()) aside[to] = nullptr;
          restored["saved"] = aside;
        }
        // the key is write-only: a new one replaces the saved one (encrypted), "" keeps it
        if (next.contains("key")) {
          std::string key = next["key"];
          key.erase(0, key.find_first_not_of(" \t\r\n"));
          key.erase(key.find_last_not_of(" \t\r\n") + 1);
          if (key.empty()) {
            next.erase("key");
          } else {
            next["key"] = secrets::seal(key, config_dir);
            next["key_hint"] = key.size() > 8 ? key.substr(key.size() - 4) : "";
          }
        }
        next.update(restored);
        // A key was entered for one server: with another address it is not sent there, but has to be entered again.
        if (next.contains("base_url") && !(next.contains("key") && !next["key"].is_null() && !restored.contains("key"))) {
          const std::string provider = next.contains("provider") ? str(next, "provider") : str(now, "provider");
          const json before = provider == str(now, "provider") ? now : now.value("saved", json::object()).value(provider, json::object());
          if (ai::server_of({provider, str(before, "base_url"), "", ""}) != ai::server_of({provider, str(next, "base_url"), "", ""})) next["key"] = next["key_hint"] = nullptr;
        }
        if (ai.value("clear_key", false)) {
          next["key"] = nullptr;
          next["key_hint"] = nullptr;
        }
        patch["ai"] = next;
      }
    }
    if (body.contains("updates")) {
      const json& u = body["updates"];
      if (!u.is_object() || !u.contains("auto_check") || !u["auto_check"].is_boolean())
        throw ServiceError(400, "updates.auto_check must be true or false");
      patch["updates"] = {{"auto_check", u["auto_check"]}};
    }
    if (body.contains("vault")) {
      if (locked) throw ServiceError(409, "the vault is set by SYNAPSE_VAULT / SYNAPSE_DB and cannot be changed here");
      if (!body["vault"].is_string()) throw ServiceError(400, "vault must be a string");
      fs::path next = checked_vault(body["vault"].get<std::string>());
      std::string now = paths::str(fs::absolute(vault_dir).lexically_normal());
      if (paths::str(next) != now) {
        json recent = json::array({now});
        for (const auto& r : settings.get().value("recent_vaults", json::array()))
          if (r.is_string() && r != paths::str(next) && r != now && recent.size() < 8) recent.push_back(r);
        patch["vault"] = paths::str(next);
        patch["recent_vaults"] = recent;
        switch_vault = true;
      }
    }
    settings.update(patch);
    json out = view_for(req);
    out["restart"] = switch_vault;
    send_json(res, out);
    if (switch_vault) restart_soon();
  });

  // ---- daily copies of the database ----
  srv.Get("/api/backups", [&](Req, Res res) { send_json(res, backups.list()); });
  srv.Post("/api/backups", [&](Req, Res res) {
    backups.make();
    send_json(res, backups.list());
  });
  srv.Post("/api/backups/restore", [&](Req req, Res res) {
    if (!backups.restore(str(parse_body(req), "id"))) throw ServiceError(404, "there is no such copy");
    send_json(res, {{"restart", true}});
    restart_soon();
  });

  // ---- access from other devices ----
  std::thread lan_thread;
  std::mutex lan_mu;
  auto stop_lan = [&] {
    if (!lan_thread.joinable()) return;
    lan_srv.stop();
    lan_srv.close_connections();  // or a slow client could hold this up
    lan_thread.join();
    lan_port = 0;
  };
  auto start_lan = [&] {
    if (lan_thread.joinable()) return;
    int port = opts_.lan_port;
    if (port == 0 || !lan_srv.bind_to_port("0.0.0.0", port)) port = lan_srv.bind_to_any_port("0.0.0.0");
    if (port <= 0) throw ServiceError(500, "could not open a port for other devices");
    lan_port = port;
    lan_thread = std::thread([&] { lan_srv.listen_after_bind(); });
    lan_srv.wait_until_ready();
    std::cout << "paired devices can connect on port " << port << std::endl;
  };
  auto access_view = [&](Req req) {
    json addresses = json::array();
    if (lan_port > 0)
      for (const auto& a : lan_addresses()) addresses.push_back({{"ip", a.ip}, {"kind", a.kind}});
    return json{{"lan", {{"available", lan_available}, {"on", lan_port > 0}, {"port", lan_port.load()}, {"addresses", addresses}}},
                {"password", {{"available", password_available}, {"set", login_required.load()}, {"fixed", password_available && access.password_fixed()}}},
                {"login_required", login_required.load()},
                {"devices", access.devices(current_device(req))}};
  };
  srv.Get("/api/auth/session", [&](Req req, Res res) {
    const bool remote = is_remote(req), required = remote || login_required, in = !current_device(req).empty();
    send_json(res, {{"required", required}, {"authenticated", in}, {"password", !remote && login_required}, {"remote", remote}, {"manage", !limited(req)}});
  });
  srv.Post("/api/auth/pair", [&](Req req, Res res) {
    if (!is_remote(req) && !login_required) throw ServiceError(409, "no login needed here");
    json body = parse_body(req);
    set_session(req, res, access.pair(str(body, "code"), str(body, "name"), caller_address(req), is_remote(req)));
    send_json(res, {{"ok", true}});
  });
  srv.Post("/api/auth/login", [&](Req req, Res res) {
    // the password is for people who run a server, paired devices never need it
    if (is_remote(req) || !login_required) throw ServiceError(409, "no password login here");
    json body = parse_body(req);
    set_session(req, res, access.login(str(body, "password"), str(body, "name"), caller_address(req), cookie(req, kKnownCookie)));
    set_cookie(req, res, kKnownCookie, access.new_known(), "/api/auth/login");
    send_json(res, {{"ok", true}});
  });
  srv.Post("/api/auth/logout", [&](Req req, Res res) {
    if (std::string id = current_device(req); !id.empty()) access.remove(id);
    set_session(req, res, "");
    res.status = 204;
  });
  srv.Get("/api/access", [&](Req req, Res res) { send_json(res, access_view(req)); });
  srv.Put("/api/access", [&](Req req, Res res) {
    json body = parse_body(req);
    if (body.contains("lan")) {
      if (!body["lan"].is_boolean()) throw ServiceError(400, "lan must be true or false");
      if (!lan_available) throw ServiceError(409, "not available on this server");
      std::lock_guard lock(lan_mu);
      const bool on = body["lan"];
      if (!on) access.set_lan(false);  // first, so it stays off whatever happens next
      if (on) start_lan();
      else stop_lan();
      if (on) access.set_lan(true);
    }
    if (body.contains("password")) {
      if (!password_available) throw ServiceError(409, "not available in the desktop app");
      if (access.password_fixed()) throw ServiceError(409, "the password is set by SYNAPSE_PASSWORD");
      if (!body["password"].is_null() && !body["password"].is_string()) throw ServiceError(400, "password must be a string");
      const std::string password = str(body, "password");
      if (body["password"].is_string() && password.empty()) throw ServiceError(400, "password too short");
      if (access.has_password()) access.confirm_password(str(body, "current"), caller_address(req));
      access.set_password(password, current_device(req));
      login_required = !password.empty();
      // whoever sets the password stays logged in
      if (login_required && current_device(req).empty()) set_session(req, res, access.login(password, str(body, "name"), caller_address(req), access.new_known()));
    }
    send_json(res, access_view(req));
  });
  srv.Post("/api/access/pair", [&](Req, Res res) {
    if (lan_port == 0 && !login_required) throw ServiceError(409, "access from other devices is off");
    send_json(res, {{"code", access.new_code()}, {"expires_in", Access::kCodeSeconds}});
  });
  srv.Post("/api/access/keys", [&](Req req, Res res) {
    if (!login_required) throw ServiceError(409, "no login needed here");
    send_json(res, {{"token", access.add_key(str(parse_body(req), "name"))}}, 201);
  });
  srv.Delete(R"(/api/access/devices/([0-9a-f]+))", [&](Req req, Res res) {
    if (!access.remove(req.matches[1])) throw ServiceError(404, "device not found");
    res.status = 204;
  });

  // ---- device sync ----
  // What other devices call. Everybody may try: only encrypted messages of a connected device get an answer.
  srv.Post("/api/sync/pair", [&](Req req, Res res) { send_json(res, sync.pair_message(parse_body(req))); });
  srv.Post("/api/sync/open", [&](Req req, Res res) { res.set_content(sync.open_session(req.body), "application/octet-stream"); });
  srv.Post("/api/sync/box", [&](Req req, Res res) {
    res.set_content(sync.box(req.get_header_value("X-Synapse-Session"), req.body), "application/octet-stream");
  });
  // What the person here does with it (only_local)
  const std::string peer_path = "/api/peers/([0-9a-f]{32})";
  auto done = [](Res res) { res.status = 204; };
  srv.Get("/api/peers", [&](Req, Res res) { send_json(res, sync.status()); });
  srv.Put("/api/peers", [&](Req req, Res res) {
    sync.rename(str(parse_body(req), "name"));
    send_json(res, sync.status());
  });
  srv.Post("/api/peers/listen", [&](Req req, Res res) {
    const json body = parse_body(req);
    sync.listen(!body.contains("on") || body["on"] != false);
    send_json(res, sync.status());
  });
  srv.Post("/api/peers/connect", [&](Req req, Res res) {
    sync.connect(str(parse_body(req), "address"));
    send_json(res, sync.status());
  });
  srv.Post("/api/peers/confirm", [&](Req req, Res res) {
    const json body = parse_body(req);
    if (!body.contains("same") || !body["same"].is_boolean()) throw ServiceError(400, "same must be true or false");
    sync.confirm(body["same"]);
    send_json(res, sync.status());
  });
  srv.Get("/api/peers/conflicts", [&](Req, Res res) { send_json(res, sync.conflicts()); });
  srv.Post("/api/peers/conflicts/canvas/resolved", [&, done](Req req, Res res) { sync.resolved_canvas(str(parse_body(req), "path")), done(res); });
  srv.Post(R"(/api/peers/conflicts/(\d+)/resolved)", [&, done](Req req, Res res) { sync.resolved(path_id(req)), done(res); });
  srv.Post(peer_path + "/sync", [&, done](Req req, Res res) { sync.sync_now(req.matches[1]), done(res); });
  srv.Post(peer_path + "/begin", [&, done](Req req, Res res) { sync.begin(req.matches[1]), done(res); });
  srv.Post(peer_path + "/deletions", [&, done](Req req, Res res) {
    const json body = parse_body(req);
    if (!body.contains("carry_out") || !body["carry_out"].is_boolean()) throw ServiceError(400, "carry_out must be true or false");
    sync.deletions(req.matches[1], body["carry_out"]), done(res);
  });
  srv.Put(peer_path, [&, done](Req req, Res res) { sync.change(req.matches[1], parse_body(req)), done(res); });
  srv.Delete(peer_path, [&, done](Req req, Res res) { sync.remove(req.matches[1]), done(res); });

  // ---- AI: the browser sends the prompt, the server adds the key and streams the answer ----
  // Response: one JSON object per line – {"text": "..."} pieces, then {"done": true} or {"error": "..."}.
  // ---- similar-notes model ----
  srv.Get("/api/semantic/models", [&](Req, Res res) {
    std::lock_guard lock(model_mu);
    send_json(res, models.describe(active_model));
  });
  srv.Post(R"(/api/semantic/models/([\w.-]+)/download)", [&](Req req, Res res) {
    if (!models.download(req.matches[1])) throw ServiceError(409, "download not possible");
    std::lock_guard lock(model_mu);
    send_json(res, models.describe(active_model));
  });
  srv.Post("/api/semantic/models/cancel", [&](Req, Res res) {
    models.cancel();
    send_json(res, {{"ok", true}});
  });
  srv.Post(R"(/api/semantic/models/([\w.-]+)/use)", [&](Req req, Res res) {
    std::string id = req.matches[1];
    std::string dir = models.dir_of(id);
    if (dir.empty()) throw ServiceError(404, "model not installed");
    auto e = load_embedder(dir);
    if (!e) throw ServiceError(500, "model could not be loaded");
    semantic.set_embedder(std::move(e));
    settings.update({{"semantic", {{"model", id == "builtin" ? json(nullptr) : json(id)}}}});
    std::lock_guard lock(model_mu);
    active_model = id;
    send_json(res, models.describe(active_model));
  });
  srv.Delete(R"(/api/semantic/models/([\w.-]+))", [&](Req req, Res res) {
    std::string id = req.matches[1];
    std::lock_guard lock(model_mu);
    if (id == active_model || !models.remove(id)) throw ServiceError(409, "model cannot be removed");
    send_json(res, models.describe(active_model));
  });

  srv.Post("/api/ai/chat", [&](Req req, Res res) {
    json body = parse_body(req);
    json ai_set = settings.get().value("ai", json::object());
    if (!ai_set.is_object()) ai_set = json::object();
    ai::Config cfg{str(ai_set, "provider"), str(ai_set, "base_url"), str(ai_set, "model"), ""};
    if (cfg.provider.empty()) throw ServiceError(409, "no AI provider is set up");
    std::string sealed = str(ai_set, "key");
    if (!sealed.empty()) {
      try {
        cfg.key = secrets::open(sealed, config_dir);
      } catch (const std::exception&) {
        throw ServiceError(409, "the saved API key cannot be read anymore (secret.key changed) – please enter it again");
      }
    }
    ai::Request r;
    r.system = body.value("system", "");
    r.max_tokens = std::clamp(body.value("max_tokens", 4096), 64, 32000);
    if (!body.contains("messages") || !body["messages"].is_array() || body["messages"].empty())
      throw ServiceError(400, "messages must be a non-empty array");
    r.messages = json::array();
    for (const auto& m : body["messages"]) {
      if (!m.is_object() || !m.contains("content") || !m["content"].is_string()) throw ServiceError(400, "each message needs a string content");
      std::string role = m.value("role", "user");
      if (role != "user" && role != "assistant") throw ServiceError(400, "role must be user or assistant");
      r.messages.push_back({{"role", role}, {"content", m["content"]}});
    }
    res.set_chunked_content_provider("application/x-ndjson", [cfg, r](size_t, httplib::DataSink& sink) {
      auto line = [&](const json& j) {
        std::string l = j.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
        return sink.write(l.data(), l.size());
      };
      const ai::Problem err = ai::chat(cfg, r, [&](const std::string& text) { return line({{"text", text}}); });
      line(err.message.empty() ? json{{"done", true}} : json{{"error", err.message}, {"kind", err.kind}});
      sink.done();
      return true;
    });
  });

  // ---- "Fragen": passages of notes and PDFs, conversations about them ----
  // Paired devices may use all of it: it reads and writes nothing but the notes' own index and the chats.
  srv.Post("/api/ask/search", [&](Req req, Res res) { send_json(res, ask.search(parse_body(req))); });
  srv.Get("/api/ask/sources", [&](Req, Res res) { send_json(res, ask.sources()); });
  srv.Put("/api/ask/pdf-text", [&](Req req, Res res) { send_json(res, ask.set_pdf_text(parse_body(req))); });
  srv.Get("/api/ask/chats", [&](Req, Res res) { send_json(res, ask.chats()); });
  srv.Get(R"(/api/ask/chats/(\d+))", [&](Req req, Res res) { send_json(res, ask.chat(path_id(req))); });
  srv.Post("/api/ask/chats", [&](Req req, Res res) { send_json(res, ask.save_chat(0, parse_body(req)), 201); });
  srv.Put(R"(/api/ask/chats/(\d+))", [&](Req req, Res res) { send_json(res, ask.save_chat(path_id(req), parse_body(req))); });
  srv.Delete(R"(/api/ask/chats/(\d+))", [&](Req req, Res res) {
    ask.delete_chat(path_id(req));
    res.status = 204;
  });

  // ---- second brain and AI wiki ----
  // Paired devices may use both: they only create, move and delete notes and folders of the vault, which
  // those devices may do anyway, and deleted pages go to the trash.
  srv.Get("/api/brain", [&](Req, Res res) { send_json(res, brain.overview()); });
  srv.Put("/api/brain", [&](Req req, Res res) { send_json(res, brain.set_options(parse_body(req))); });
  srv.Post("/api/brain/capture", [&](Req req, Res res) { send_json(res, brain.capture(parse_body(req)), 201); });
  srv.Get(R"(/api/brain/suggest/(\d+))", [&](Req req, Res res) { send_json(res, brain.suggest(path_id(req))); });
  srv.Post("/api/brain/projects", [&](Req req, Res res) { send_json(res, brain.create_project(parse_body(req)), 201); });
  srv.Put("/api/brain/projects", [&](Req req, Res res) { send_json(res, brain.update_project(parse_body(req))); });
  srv.Post("/api/brain/archive", [&](Req req, Res res) { send_json(res, brain.archive(parse_body(req))); });
  srv.Post("/api/brain/reopen", [&](Req req, Res res) { send_json(res, brain.reopen(parse_body(req))); });

  srv.Get("/api/wikis", [&](Req, Res res) { send_json(res, wiki.list()); });
  srv.Post("/api/wikis", [&](Req req, Res res) { send_json(res, wiki.create(parse_body(req)), 201); });
  srv.Get(R"(/api/wikis/(\d+))", [&](Req req, Res res) { send_json(res, wiki.get(path_id(req))); });
  srv.Put(R"(/api/wikis/(\d+))", [&](Req req, Res res) { send_json(res, wiki.update(path_id(req), parse_body(req))); });
  srv.Delete(R"(/api/wikis/(\d+))", [&](Req req, Res res) {
    wiki.remove(path_id(req));
    res.status = 204;
  });
  srv.Get(R"(/api/wikis/(\d+)/sources)", [&](Req req, Res res) { send_json(res, wiki.sources(path_id(req))); });
  srv.Post(R"(/api/wikis/(\d+)/text)", [&](Req req, Res res) { send_json(res, wiki.source_text(path_id(req), parse_body(req))); });
  srv.Put(R"(/api/wikis/(\d+)/run)", [&](Req req, Res res) { send_json(res, wiki.save_run(path_id(req), parse_body(req))); });
  srv.Post(R"(/api/wikis/(\d+)/pages)", [&](Req req, Res res) { send_json(res, wiki.apply(path_id(req), parse_body(req))); });
  srv.Post(R"(/api/wikis/(\d+)/pages/drop)", [&](Req req, Res res) { send_json(res, wiki.drop_page(path_id(req), parse_body(req))); });

  // ---- highlights in PDFs, kept in an ordinary note: paired devices may use them like notes ----
  srv.Get("/api/pdf/highlights", [&](Req req, Res res) { send_json(res, pdf_notes.list(req.get_param_value("pdf"))); });
  srv.Post("/api/pdf/highlights", [&](Req req, Res res) { send_json(res, pdf_notes.add(parse_body(req)), 201); });
  srv.Put("/api/pdf/highlights", [&](Req req, Res res) { send_json(res, pdf_notes.change(parse_body(req))); });
  srv.Post("/api/pdf/highlights/remove", [&](Req req, Res res) { send_json(res, pdf_notes.remove(parse_body(req))); });
  srv.Post("/api/pdf/insert", [&](Req req, Res res) { send_json(res, pdf_notes.insert(parse_body(req))); });

  // ---- text recognition for scans (see scans.hpp and only_local) ----
  auto ocr_view = [&](Req req) {
    json s = scans.status();
    const json saved = settings.get().value("ocr", json::object());
    s["auto"] = !saved.is_object() || !saved.contains("auto") || saved["auto"] != false;
    s["manage"] = !limited(req);
    return s;
  };
  auto page_param = [](Req req) {
    const std::string p = req.get_param_value("page");
    return p.empty() ? 0 : std::stoi(p);
  };
  srv.Get("/api/ocr", [&](Req req, Res res) { send_json(res, ocr_view(req)); });
  srv.Put("/api/ocr", [&](Req req, Res res) {
    json body = parse_body(req);
    if (!body.contains("auto") || !body["auto"].is_boolean()) throw ServiceError(400, "auto must be true or false");
    settings.update({{"ocr", {{"auto", body["auto"]}}}});
    send_json(res, ocr_view(req));
  });
  srv.Delete("/api/ocr", [&](Req req, Res res) {
    scans.remove();
    send_json(res, ocr_view(req));
  });
  srv.Post("/api/ocr/download", [&](Req req, Res res) {
    scans.download();
    send_json(res, ocr_view(req));
  });
  srv.Post("/api/ocr/cancel", [&](Req req, Res res) {
    scans.cancel_download();
    send_json(res, ocr_view(req));
  });
  srv.Get("/api/ocr/pending", [&](Req, Res res) { send_json(res, scans.pending()); });
  srv.Get("/api/ocr/page", [&](Req req, Res res) { send_json(res, scans.page(req.get_param_value("name"), page_param(req))); });
  // body: one byte per pixel; ?w=&h= its size. An empty body = nothing to read here
  srv.Post("/api/ocr/page", [&](Req req, Res res) {
    const std::string name = req.get_param_value("name"), w = req.get_param_value("w"), h = req.get_param_value("h");
    if (req.body.empty()) return send_json(res, scans.skip(name, page_param(req)));
    send_json(res, scans.read(name, page_param(req), req.body, std::stoi(w), std::stoi(h), [&] { return req.is_connection_closed(); }));
  });

  // Folder browser for picking a vault (only where the vault can be switched).
  srv.Get("/api/fs/dirs", [&](Req req, Res res) {
    if (locked) throw ServiceError(409, "the vault is fixed by the server configuration");
    std::string raw = req.get_param_value("path");
    fs::path dir = raw.empty() ? fs::absolute(vault_dir).parent_path() : paths::expand(raw).lexically_normal();
    std::error_code ec;
    if (!dir.is_absolute() || !fs::is_directory(dir, ec)) throw ServiceError(404, "folder not found");
    json dirs = json::array();
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
      std::error_code e2;
      if (!it->is_directory(e2)) continue;
      std::string name = paths::str(it->path().filename());
      if (name.empty() || name[0] == '.' || name[0] == '$') continue;
      bool known = fs::exists(it->path() / ".synapse", e2) || fs::exists(it->path() / ".obsidian", e2);
      dirs.push_back({{"name", name}, {"vault", known}});
      if (dirs.size() >= 1000) break;
    }
    std::sort(dirs.begin(), dirs.end(),
              [](const json& a, const json& b) { return a["name"].get<std::string>() < b["name"].get<std::string>(); });
    json parent = dir.has_parent_path() && dir.parent_path() != dir ? json(paths::str(dir.parent_path())) : json(nullptr);
    send_json(res, {{"path", paths::str(dir)}, {"parent", parent}, {"home", paths::str(paths::home())}, {"dirs", dirs}});
  });

  // Markdown → editor document (imports, AI answers)
  srv.Post("/api/markdown", [&](Req req, Res res) {
    json body = parse_body(req);
    if (!body.contains("markdown") || !body["markdown"].is_string()) throw ServiceError(400, "markdown must be a string");
    json out = {{"doc", markdown_to_doc(body["markdown"].get<std::string>())}};
    if (body.value("normalize", false)) out["markdown"] = doc_to_markdown(out["doc"]);  // as it will be saved
    send_json(res, out);
  });


  // ---- published pages: only for whoever runs the server, see only_local() ----
  main_srv.Post(PublicPages::kRoute, [&](Req req, Res res) { pages.check_password(req, res); });
  auto shares_view = [&] {
    const char* missing = !password_available ? "desktop" : !login_required ? "password" : "";
    return json{{"missing", missing}, {"enabled", *missing == 0 && shares.enabled()}, {"pages", *missing == 0 ? shares.list() : json::array()}};
  };
  auto need_password = [&] {
    if (!password_available || !login_required) throw ServiceError(409, "only possible on a server with a password");
  };
  srv.Get("/api/shares", [&](Req, Res res) { send_json(res, shares_view()); });
  srv.Put("/api/shares", [&](Req req, Res res) {
    json body = parse_body(req);
    if (!body.contains("enabled") || !body["enabled"].is_boolean()) throw ServiceError(400, "enabled must be true or false");
    need_password();
    shares.set_enabled(body["enabled"]);
    send_json(res, shares_view());
  });
  srv.Post("/api/shares", [&](Req req, Res res) {
    need_password();
    send_json(res, shares.publish(parse_body(req)), 201);
  });
  srv.Put(R"(/api/shares/(\d+))", [&](Req req, Res res) { send_json(res, shares.update(path_id(req), parse_body(req))); });
  srv.Delete(R"(/api/shares/(\d+))", [&](Req req, Res res) {
    shares.remove(path_id(req));
    res.status = 204;
  });
  // desktop app: the web view of the system may not be able to save a file itself
  srv.Post("/api/save-file", [&](Req req, Res res) {
    if (!opts_.desktop) throw ServiceError(409, "only in the desktop app");
    if (!req.form.has_file("file")) throw ServiceError(400, "multipart field 'file' missing");
    const auto f = req.form.get_file("file");
    send_json(res, {{"path", paths::str(save_download(f.filename, f.content))}}, 201);
  });

  // ---- canvases: files of the vault like notes, so paired devices may use them ----
  srv.Get("/api/canvas", [&](Req req, Res res) { send_json(res, canvases.read(req.get_param_value("path"))); });
  srv.Post("/api/canvas", [&](Req req, Res res) {
    json b = parse_body(req);
    send_json(res, canvases.create(str(b, "folder"), str(b, "title"), str(b, "text")), 201);
  });
  srv.Put("/api/canvas", [&](Req req, Res res) {
    json b = parse_body(req);
    send_json(res, canvases.write(str(b, "path"), str(b, "text"), str(b, "base"), b.contains("copy") && b["copy"] == true));
  });
  srv.Put("/api/canvas/move", [&](Req req, Res res) {
    json b = parse_body(req);
    send_json(res, canvases.move(str(b, "path"), str(b, "folder"), str(b, "title")));
  });
  srv.Delete("/api/canvas", [&](Req req, Res res) {
    canvases.remove(req.get_param_value("path"));
    res.status = 204;
  });
  srv.Get("/api/canvas/search", [&](Req req, Res res) { send_json(res, canvases.search(req.get_param_value("q"))); });
  srv.Get("/api/canvas/file", [&](Req req, Res res) {
    std::string type;
    const fs::path file = canvases.media(req.get_param_value("path"), type);
    // shown inside a card or the PDF viewer; opened directly it is a download, never a page
    res.set_header("Content-Disposition", "attachment");
    res.set_file_content(paths::str(file), type);
  });

  // ---- notes ----
  srv.Get("/api/notes", [&](Req, Res res) { send_json(res, svc.list_notes()); });
  srv.Get(R"(/api/notes/(\d+))", [&](Req req, Res res) {
    json n = svc.get_note(path_id(req));
    if (req.get_param_value("format") == "markdown") n["markdown"] = svc.note_markdown(path_id(req));
    send_json(res, n);
  });
  srv.Post("/api/notes", [&](Req req, Res res) {
    std::string title, content;
    bool md;
    json body = parse_body(req);
    note_fields(body, title, content, md);
    std::string folder = body.value("folder", "");
    if (body.contains("parent_id") && body["parent_id"].is_number_integer()) {
      if (md) content = markdown_to_doc(content).dump();
      return send_json(res, svc.create_subpage(body["parent_id"].get<int64_t>(), title, content), 201);
    }
    send_json(res, md ? svc.create_note_markdown(title, content, folder) : svc.create_note(title, content, folder), 201);
  });
  // note of a day, e.g. /api/daily/2026-12-21: opened, or created when there is none
  srv.Post(R"(/api/daily/([\d-]+))", [&](Req req, Res res) {
    json body = parse_body(req);
    const std::string time = str(body, "time");
    send_json(res, svc.open_daily(req.matches[1], time.empty() ? "00:00" : time, str(body, "lang")));
  });
  srv.Post(R"(/api/templates/(\d+)/render)", [&](Req req, Res res) {
    json body = parse_body(req);
    send_json(res, svc.render_template(path_id(req), str(body, "title"), str(body, "now"), str(body, "lang")));
  });
  srv.Put(R"(/api/notes/(\d+)/move)", [&](Req req, Res res) {
    send_json(res, svc.move_note(path_id(req), parse_body(req).value("folder", "")));
  });

  // ---- folders ----
  srv.Get("/api/tree", [&](Req req, Res res) {
    json tree = svc.tree();
    tree["canvases"] = canvases.list();
    send_json(res, tree);
    // mostly nothing has changed
    const std::string tag = '"' + Sha256::of(res.body).substr(0, 32) + '"';
    res.set_header("ETag", tag);
    if (req.get_header_value("If-None-Match") == tag) {
      res.body.clear();
      res.status = 304;
    }
  });
  srv.Post("/api/folders", [&](Req req, Res res) {
    send_json(res, {{"path", svc.create_folder(parse_body(req).value("path", ""))}}, 201);
  });
  srv.Put("/api/folders", [&](Req req, Res res) {
    json b = parse_body(req);
    svc.rename_folder(b.value("from", ""), b.value("to", ""));
    send_json(res, {{"path", Vault::clean_folder(b.value("to", ""))}});
  });
  srv.Put("/api/folders/meta", [&](Req req, Res res) {
    json body = parse_body(req);
    svc.set_folder_meta(body.value("path", ""), body.value("color", ""), body.value("icon", ""));
    res.status = 204;
  });
  srv.Delete("/api/folders", [&](Req req, Res res) {
    svc.delete_folder(req.get_param_value("path"));
    res.status = 204;
  });
  srv.Put(R"(/api/notes/(\d+))", [&](Req req, Res res) {
    std::string title, content;
    bool md;
    json body = parse_body(req);
    int64_t id = path_id(req);
    // a rename-only request keeps the body instead of emptying the note
    if (!body.contains("content") && !body.contains("markdown")) body["content"] = svc.get_note(id)["content"];
    if (!body.contains("title")) body["title"] = svc.get_note(id)["title"];
    note_fields(body, title, content, md);
    // `base`: updated_at of the text the editor started from; what others wrote since then goes to the history
    SaveInfo info;
    if (body.contains("base") && body["base"].is_number_integer()) info.base = body["base"].get<int64_t>();
    if (body.contains("editor") && body["editor"].is_string() && body["editor"].get_ref<const std::string&>().size() <= 64) info.editor = body["editor"];
    if (md) content = markdown_to_doc(content).dump();
    const json saved = svc.save_note(id, title, content, info);
    if (saved.contains("deleted")) return send_json(res, {{"error", "this note was deleted"}, {"key", saved["deleted"]}}, 410);
    send_json(res, saved);
  });

  // ---- earlier versions, trash ----
  // Paired devices may look and restore; only the computer itself may delete for good.
  srv.Get(R"(/api/notes/(\d+)/versions)", [&](Req req, Res res) { send_json(res, svc.versions(path_id(req))); });
  srv.Get(R"(/api/notes/(\d+)/versions/(\d+))", [&](Req req, Res res) { send_json(res, svc.version(path_id(req), std::stoll(req.matches[2]))); });
  srv.Post(R"(/api/notes/(\d+)/versions/(\d+)/restore)", [&](Req req, Res res) {
    send_json(res, svc.restore_version(path_id(req), std::stoll(req.matches[2])));
  });
  srv.Post(R"(/api/notes/(\d+)/versions)", [&](Req req, Res res) {
    svc.keep_version(path_id(req), str(parse_body(req), "reason"));
    res.status = 204;
  });
  // Canvases are only files; the notes have a history in the database besides.
  auto trash = [&] {
    json all = svc.trash();
    for (auto& c : canvases.trash()) all.push_back(c);
    std::stable_sort(all.begin(), all.end(), [](const json& a, const json& b) { return a["at"].get<int64_t>() > b["at"].get<int64_t>(); });
    return all;
  };
  auto canvas_keys = [](json& keys) {  // takes them out of the list
    std::vector<std::string> own;
    json notes = json::array();
    if (!keys.is_array() || keys.size() > 1000) return own;
    for (const auto& k : keys)
      if (k.is_string() && CanvasFiles::is_trash_key(k.get<std::string>())) own.push_back(k);
      else notes.push_back(k);
    keys = notes;
    return own;
  };
  srv.Get("/api/trash", [&](Req, Res res) { send_json(res, trash()); });
  srv.Get("/api/trash/item", [&](Req req, Res res) { send_json(res, svc.trash_item(req.get_param_value("key"))); });
  srv.Post("/api/trash/restore", [&](Req req, Res res) {
    json keys = parse_body(req).value("keys", json());
    const auto own = canvas_keys(keys);
    json done = own.empty() || !keys.empty() ? svc.restore_trash(keys) : json{{"restored", json::array()}, {"failed", 0}};
    int back = 0;
    for (const auto& k : own) back += canvases.restore(k);
    done["canvases"] = back;
    done["failed"] = done["failed"].get<int>() + static_cast<int>(own.size()) - back;
    send_json(res, done);
  });
  srv.Post("/api/trash/purge", [&](Req req, Res res) {
    if (limited(req)) throw ServiceError(403, "only possible on the computer itself");
    json keys = parse_body(req).value("keys", json());
    if (keys == "all")
      for (const auto& c : canvases.trash()) canvases.purge(c["key"]);
    const auto own = canvas_keys(keys);
    int removed = own.empty() || !keys.empty() ? svc.purge_trash(keys) : 0;
    for (const auto& k : own) removed += canvases.purge(k);
    send_json(res, {{"removed", removed}});
  });
  srv.Delete(R"(/api/notes/(\d+))", [&](Req req, Res res) {
    svc.delete_note(path_id(req));
    res.status = 204;
  });
  srv.Get(R"(/api/notes/(\d+)/backlinks)", [&](Req req, Res res) { send_json(res, svc.backlinks(path_id(req))); });
  srv.Get(R"(/api/notes/(\d+)/similar)", [&](Req req, Res res) { send_json(res, svc.similar(path_id(req), 8, false)); });
  srv.Get(R"(/api/notes/(\d+)/similar/(\d+)/why)", [&](Req req, Res res) {
    const auto best = passages.closest(path_id(req), path_id(req, 2));
    auto shown = [](const Passage& p) { return json{{"heading", p.heading}, {"anchor", p.anchor}, {"text", fields::shortened(p.text, 400)}}; };
    send_json(res, best ? json{{"here", shown(best->first)}, {"there", shown(best->second)}} : json::object());
  });
  // "Does not fit". Also for paired devices: they may write the notes themselves, this only hides a suggestion.
  srv.Get(R"(/api/notes/(\d+)/unlike)", [&](Req req, Res res) { send_json(res, svc.unlike(path_id(req))); });
  srv.Put(R"(/api/notes/(\d+)/unlike/(\d+))", [&](Req req, Res res) {
    svc.set_unlike(path_id(req), path_id(req, 2), true);
    res.status = 204;
  });
  srv.Delete(R"(/api/notes/(\d+)/unlike/(\d+))", [&](Req req, Res res) {
    svc.set_unlike(path_id(req), path_id(req, 2), false);
    res.status = 204;
  });
  srv.Get(R"(/api/notes/(\d+)/databases)", [&](Req req, Res res) { send_json(res, svc.databases(path_id(req))); });
  srv.Get(R"(/api/notes/(\d+)/cards)", [&](Req req, Res res) { send_json(res, svc.note_cards(path_id(req))); });

  srv.Get("/api/search", [&](Req req, Res res) { send_json(res, svc.search(req.get_param_value("q"))); });
  srv.Get("/api/semantic-search", [&](Req req, Res res) { send_json(res, svc.semantic_search(req.get_param_value("q"))); });
  srv.Get("/api/graph", [&](Req, Res res) { send_json(res, svc.graph()); });

  // ---- flashcards ----
  // ?ahead: with the cards that would come back in a few minutes.
  // ?exam=<id> and/or ?path=<folder or note file> narrow a review session
  auto scope_param = [](Req req) {
    std::string e = req.get_param_value("exam");
    return CardScope{e.empty() ? int64_t{0} : std::stoll(e), req.get_param_value("path")};
  };
  srv.Post(R"(/api/notes/(\d+)/explain)", [&](Req req, Res res) {
    json body = parse_body(req);
    if (body.contains("text") && !body["text"].is_string()) throw ServiceError(400, "text must be a string");
    send_json(res, svc.explain(path_id(req), body.value("text", "")));
  });
  srv.Get("/api/confusables", [&](Req req, Res res) { send_json(res, svc.confusables(scope_param(req))); });
  // ?at=<unix ms> forecasts the knowledge map for that day, ?study=<minutes per day> assumes studying until then
  srv.Get("/api/mastery", [&](Req req, Res res) {
    std::string at = req.get_param_value("at"), study = req.get_param_value("study");
    send_json(res, svc.mastery(at.empty() ? 0 : std::stoll(at), study.empty() ? 0 : std::stoi(study)));
  });
  srv.Get("/api/review/stats", [&](Req req, Res res) { send_json(res, svc.review_stats(scope_param(req))); });
  srv.Get("/api/review/queue", [&](Req req, Res res) { send_json(res, svc.review_queue(scope_param(req), 100, true, req.has_param("ahead"))); });
  srv.Post(R"(/api/cards/(\d+)/review)", [&](Req req, Res res) {
    const json body = parse_body(req);
    send_json(res, svc.review_card(path_id(req), body.value("rating", 0), fields::text(body, "ref", 1000)));
  });

  // Imported cards go on where they were in the other app.
  srv.Post("/api/cards/progress", [&](Req req, Res res) { send_json(res, svc.import_progress(parse_body(req))); });

  // ---- learning without a connection (offline.hpp) ----
  // Made for paired devices: they get what they may read anyway, and add ratings and new notes.
  srv.Get("/api/offline/pack", [&](Req, Res res) { send_json(res, offline.pack()); });
  srv.Post("/api/offline/notes", [&](Req req, Res res) { send_json(res, offline.notes(parse_body(req))); });
  srv.Post("/api/offline/deliver", [&](Req req, Res res) { send_json(res, offline.deliver(parse_body(req))); });

  // ---- exams ----
  srv.Get("/api/exams", [&](Req, Res res) { send_json(res, svc.list_exams()); });
  srv.Get(R"(/api/exams/(\d+))", [&](Req req, Res res) { send_json(res, svc.get_exam(path_id(req))); });
  srv.Post("/api/exams", [&](Req req, Res res) { send_json(res, svc.create_exam(parse_body(req)), 201); });
  srv.Put(R"(/api/exams/(\d+))", [&](Req req, Res res) { send_json(res, svc.update_exam(path_id(req), parse_body(req))); });
  srv.Delete(R"(/api/exams/(\d+))", [&](Req req, Res res) {
    svc.delete_exam(path_id(req));
    res.status = 204;
  });

  // ---- mock exams: only questions and grades of notes the caller may read anyway, so paired devices may use them ----
  srv.Get(R"(/api/exams/(\d+)/tests)", [&](Req req, Res res) { send_json(res, svc.list_mock_tests(path_id(req))); });
  srv.Post(R"(/api/exams/(\d+)/tests)", [&](Req req, Res res) { send_json(res, svc.start_mock_test(path_id(req), parse_body(req)), 201); });
  srv.Get(R"(/api/tests/(\d+))", [&](Req req, Res res) { send_json(res, svc.mock_test_json(path_id(req))); });
  srv.Put(R"(/api/tests/(\d+)/answer)", [&](Req req, Res res) {
    svc.save_mock_answer(path_id(req), parse_body(req));
    res.status = 204;
  });
  srv.Post(R"(/api/tests/(\d+)/finish)", [&](Req req, Res res) { send_json(res, svc.finish_mock_test(path_id(req))); });
  srv.Put(R"(/api/tests/(\d+)/grades)", [&](Req req, Res res) { send_json(res, svc.grade_mock_test(path_id(req), parse_body(req))); });
  srv.Post(R"(/api/tests/(\d+)/schedule)", [&](Req req, Res res) { send_json(res, svc.schedule_mock_test(path_id(req))); });
  srv.Delete(R"(/api/tests/(\d+))", [&](Req req, Res res) {
    svc.delete_mock_test(path_id(req));
    res.status = 204;
  });

  // ---- uploads (images live in the vault's attachments folder) ----
  srv.Post("/api/uploads", [&](Req req, Res res) {
    if (!req.form.has_file("file")) throw ServiceError(400, "multipart field 'file' missing");
    const auto f = req.form.get_file("file");
    send_json(res, {{"url", svc.save_upload(f.filename, f.content)}}, 201);
  });
  srv.set_mount_point("/uploads/", paths::str(vault.attachments()));

  // ---- MCP (Streamable HTTP; responses are plain JSON, no SSE stream) ----
  srv.Post("/mcp", [&](Req req, Res res) {
    auto msg = nested_too_deeply(req.body) ? json(json::value_t::discarded) : json::parse(req.body, nullptr, false);
    if (msg.is_discarded()) {
      return send_json(res, {{"jsonrpc", "2.0"}, {"id", nullptr}, {"error", {{"code", -32700}, {"message", "parse error"}}}}, 400);
    }
    auto reply = mcp.handle(msg);
    if (!reply) {
      res.status = 202;
      return;
    }
    send_json(res, *reply);
  });
  srv.Get("/mcp", [](Req, Res res) { res.status = 405; });


  for (auto* s : {&main_srv, &lan_srv}) s->set_file_extension_and_mimetype_mapping("webmanifest", "application/manifest+json");
  if (!opts_.static_dir.empty()) srv.set_mount_point("/", opts_.static_dir);

  {
    std::lock_guard lock(mu_);
    if (stopping_) return true;
    // a restart keeps the port the first run got
    int port = bound_port_ > 0 ? bound_port_ : opts_.port;
    if (port == 0) port = main_srv.bind_to_any_port(opts_.host);
    else if (!main_srv.bind_to_port(opts_.host, port)) port = -1;
    if (port <= 0) {
      std::cerr << "failed to bind " << opts_.host << ":" << opts_.port << "\n";
      bound_port_ = -1;
      cv_.notify_all();
      return false;
    }
    bound_port_ = port;
    current_ = &main_srv;
    restarting_ = false;
    cv_.notify_all();
    std::cout << "synapse " SYNAPSE_VERSION " on http://" << opts_.host << ":" << port << "  (vault "
              << paths::str(fs::absolute(vault_dir)) << ", MCP at /mcp)" << std::endl;
  }
  if (lan_available && access.lan()) {
    try {
      std::lock_guard lock(lan_mu);
      start_lan();
    } catch (const std::exception& e) {
      std::cerr << e.what() << "\n";
    }
  }
  if (db_path != ":memory:") backups.start();
  main_srv.listen_after_bind();
  stop_lan();
  std::lock_guard lock(mu_);
  current_ = nullptr;
  restart = restarting_ && !stopping_;
  return true;
}
