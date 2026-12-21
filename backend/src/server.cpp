#include "server.hpp"

#include <httplib.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <json.hpp>
#include <set>
#include <sstream>
#include <thread>

#include "markdown.hpp"
#include "mcp.hpp"
#include "models.hpp"
#include "note_store.hpp"
#include "semantic_index.hpp"
#include "service.hpp"
#include "ai.hpp"
#include "secrets.hpp"
#include "settings.hpp"
#include "vault.hpp"
#include "version.hpp"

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
  res.set_content(body.dump(), "application/json");
}

int64_t path_id(const httplib::Request& req) { return std::stoll(req.matches[1]); }

json parse_body(const httplib::Request& req) {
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

}  // namespace

SynapseServer::SynapseServer(ServerOptions opts) : opts_(std::move(opts)) {}
SynapseServer::~SynapseServer() = default;

bool SynapseServer::run() {
  for (;;) {
    bool restart = false;
    if (!serve_once(restart)) return false;
    if (!restart) return true;
    std::cout << "restarting with the new vault" << std::endl;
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

  NoteStore store(db_path);
  // "Similar notes" model: the shipped one, or a larger one the user downloaded in the settings
  ModelManager models(config_dir / "models", opts_.model_dir);
  std::string active_model = "builtin";
  if (initial.contains("semantic") && initial["semantic"].is_object())
    if (std::string id = initial["semantic"].value("model", ""); !id.empty() && !models.dir_of(id).empty()) active_model = id;
  std::mutex model_mu;  // guards active_model
  SemanticIndex semantic(store, load_embedder(models.dir_of(active_model)));
  Vault vault(
      store, vault_dir, [&](int64_t id) { semantic.note_changed(id); }, [&](int64_t id) { semantic.note_removed(id); });
  vault.start();
  Service svc(store, semantic, vault);
  svc.set_study_options(study_from(initial));
  McpServer mcp(svc);

  httplib::Server srv;
  srv.set_payload_max_length(25 * 1024 * 1024);
  const HostPolicy hosts(opts_.allowed_hosts);
  srv.set_pre_routing_handler([&hosts](const httplib::Request& req, httplib::Response& res) {
    auto deny = [&](const char* why) {
      send_json(res, {{"error", why}}, 403);
      return httplib::Server::HandlerResponse::Handled;
    };
    if (!hosts.host_ok(req.get_header_value("Host"))) return deny("host not allowed (set SYNAPSE_ALLOWED_HOSTS)");
    if (req.has_header("Origin")) {
      std::string origin = req.get_header_value("Origin");
      if (!hosts.origin_ok(origin)) return deny("origin not allowed");
      // only our own origins may read responses (dev server on another port, reverse proxy)
      res.set_header("Access-Control-Allow-Origin", origin);
      res.set_header("Vary", "Origin");
      res.set_header("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      res.set_header("Access-Control-Allow-Headers", "Content-Type, Mcp-Session-Id, Mcp-Protocol-Version");
    }
    return httplib::Server::HandlerResponse::Unhandled;
  });
  srv.Options(R"(/(api|mcp).*)", [](const httplib::Request&, httplib::Response& res) { res.status = 204; });

  srv.set_exception_handler([](const httplib::Request&, httplib::Response& res, std::exception_ptr ep) {
    try {
      std::rethrow_exception(ep);
    } catch (const ServiceError& e) {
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
  });

  using Req = const httplib::Request&;
  using Res = httplib::Response&;

  srv.Get("/api/status", [&](Req, Res res) {
    json s = svc.status();
    s["version"] = SYNAPSE_VERSION;
    send_json(res, s);
  });

  // ---- settings ----
  // Where to look for new versions. Overridable for testing (SYNAPSE_UPDATE_FEED).
  const char* feed_env = std::getenv("SYNAPSE_UPDATE_FEED");
  const std::string update_feed = feed_env && *feed_env ? feed_env : "https://api.github.com/repos/moritzjh/Synapse/releases/latest";
  auto view = [&] {
    json s = settings.get();
    json ai = s.value("ai", json::object());
    if (!ai.is_object()) ai = json::object();
    auto study = svc.study_options();
    return json{
        {"version", SYNAPSE_VERSION},
        {"desktop", opts_.desktop},
        {"vault",
         {{"path", paths::str(fs::absolute(vault_dir))}, {"locked", locked}, {"recent", s.value("recent_vaults", json::array())}}},
        {"study", {{"new_cards_per_day", study.new_cards_per_day}, {"desired_retention", study.desired_retention}}},
        // the key itself never leaves the server, only whether one is saved
        {"ai",
         {{"provider", str(ai, "provider")},
          {"base_url", str(ai, "base_url")},
          {"model", str(ai, "model")},
          {"has_key", !str(ai, "key").empty()},
          {"key_hint", str(ai, "key_hint")}}},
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
  srv.Get("/api/settings", [&](Req, Res res) { send_json(res, view()); });
  srv.Put("/api/settings", [&](Req req, Res res) {
    json body = parse_body(req);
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
      patch["study"] = {{"new_cards_per_day", o.new_cards_per_day}, {"desired_retention", o.desired_retention}};
    }
    if (body.contains("ai")) {
      const json& ai = body["ai"];
      if (ai.is_null()) {
        patch["ai"] = nullptr;
      } else {
        if (!ai.is_object()) throw ServiceError(400, "ai must be an object");
        json next = json::object();
        for (const char* k : {"provider", "base_url", "model", "key"}) {
          if (!ai.contains(k)) continue;
          if (!ai[k].is_string() || ai[k].get<std::string>().size() > 4000)
            throw ServiceError(400, std::string("ai.") + k + " must be a short string");
          next[k] = ai[k];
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
    json out = view();
    out["restart"] = switch_vault;
    send_json(res, out);
    // the response goes out first, then everything restarts on the same port
    if (switch_vault)
      std::thread([this] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        request_restart();
      }).detach();
  });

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
    res.set_header("Cache-Control", "no-store");
    res.set_chunked_content_provider("application/x-ndjson", [cfg, r](size_t, httplib::DataSink& sink) {
      auto line = [&](const json& j) {
        std::string l = j.dump() + "\n";
        return sink.write(l.data(), l.size());
      };
      std::string err = ai::chat(cfg, r, [&](const std::string& text) { return line({{"text", text}}); });
      line(err.empty() ? json{{"done", true}} : json{{"error", err}});
      sink.done();
      return true;
    });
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
    send_json(res, {{"doc", markdown_to_doc(body["markdown"].get<std::string>())}});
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
  srv.Put(R"(/api/notes/(\d+)/move)", [&](Req req, Res res) {
    send_json(res, svc.move_note(path_id(req), parse_body(req).value("folder", "")));
  });

  // ---- folders ----
  srv.Get("/api/tree", [&](Req, Res res) { send_json(res, svc.tree()); });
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
    send_json(res, md ? svc.update_note_markdown(id, title, content) : svc.update_note(id, title, content));
  });
  srv.Delete(R"(/api/notes/(\d+))", [&](Req req, Res res) {
    svc.delete_note(path_id(req));
    res.status = 204;
  });
  srv.Get(R"(/api/notes/(\d+)/backlinks)", [&](Req req, Res res) { send_json(res, svc.backlinks(path_id(req))); });
  srv.Get(R"(/api/notes/(\d+)/similar)", [&](Req req, Res res) { send_json(res, svc.similar(path_id(req))); });
  srv.Get(R"(/api/notes/(\d+)/databases)", [&](Req req, Res res) { send_json(res, svc.databases(path_id(req))); });
  srv.Get(R"(/api/notes/(\d+)/cards)", [&](Req req, Res res) { send_json(res, svc.note_cards(path_id(req))); });

  srv.Get("/api/search", [&](Req req, Res res) { send_json(res, svc.search(req.get_param_value("q"))); });
  srv.Get("/api/semantic-search", [&](Req req, Res res) { send_json(res, svc.semantic_search(req.get_param_value("q"))); });
  srv.Get("/api/graph", [&](Req, Res res) { send_json(res, svc.graph()); });

  // ---- flashcards ----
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
  srv.Get("/api/review/queue", [&](Req req, Res res) { send_json(res, svc.review_queue(scope_param(req))); });
  srv.Post(R"(/api/cards/(\d+)/review)", [&](Req req, Res res) {
    send_json(res, svc.review_card(path_id(req), parse_body(req).value("rating", 0)));
  });

  // ---- exams ----
  srv.Get("/api/exams", [&](Req, Res res) { send_json(res, svc.list_exams()); });
  srv.Get(R"(/api/exams/(\d+))", [&](Req req, Res res) { send_json(res, svc.get_exam(path_id(req))); });
  srv.Post("/api/exams", [&](Req req, Res res) { send_json(res, svc.create_exam(parse_body(req)), 201); });
  srv.Put(R"(/api/exams/(\d+))", [&](Req req, Res res) { send_json(res, svc.update_exam(path_id(req), parse_body(req))); });
  srv.Delete(R"(/api/exams/(\d+))", [&](Req req, Res res) {
    svc.delete_exam(path_id(req));
    res.status = 204;
  });

  // ---- uploads (images live in the vault's attachments folder) ----
  srv.Post("/api/uploads", [&](Req req, Res res) {
    if (!req.has_file("file")) throw ServiceError(400, "multipart field 'file' missing");
    const auto& f = req.get_file_value("file");
    send_json(res, {{"url", svc.save_upload(f.filename, f.content)}}, 201);
  });
  srv.set_mount_point("/uploads", vault.attachments().string());

  // ---- MCP (Streamable HTTP; responses are plain JSON, no SSE stream) ----
  srv.Post("/mcp", [&](Req req, Res res) {
    auto msg = json::parse(req.body, nullptr, false);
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


  srv.set_file_extension_and_mimetype_mapping("webmanifest", "application/manifest+json");
  if (!opts_.static_dir.empty()) srv.set_mount_point("/", opts_.static_dir);

  {
    std::lock_guard lock(mu_);
    if (stopping_) return true;
    // a restart keeps the port the first run got
    int port = bound_port_ > 0 ? bound_port_ : opts_.port;
    if (port == 0) port = srv.bind_to_any_port(opts_.host);
    else if (!srv.bind_to_port(opts_.host, port)) port = -1;
    if (port <= 0) {
      std::cerr << "failed to bind " << opts_.host << ":" << opts_.port << "\n";
      bound_port_ = -1;
      cv_.notify_all();
      return false;
    }
    bound_port_ = port;
    current_ = &srv;
    restarting_ = false;
    cv_.notify_all();
    std::cout << "synapse " SYNAPSE_VERSION " on http://" << opts_.host << ":" << port << "  (vault "
              << paths::str(fs::absolute(vault_dir)) << ", MCP at /mcp)" << std::endl;
  }
  srv.listen_after_bind();
  std::lock_guard lock(mu_);
  current_ = nullptr;
  restart = restarting_ && !stopping_;
  return true;
}
