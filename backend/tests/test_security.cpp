// Attacks somebody could try against a copy of Synapse that is reachable from the internet, or with a vault made to do
// harm. Each of these worked once. `synapse_tests --security` runs only these.
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>
#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <httplib.h>

#include "canvas_files.hpp"
#include "headers.hpp"
#include "note_store.hpp"
#include "secrets.hpp"
#include "server.hpp"
#include "service.hpp"
#include "settings.hpp"
#include "vault.hpp"
#include "test_security.hpp"

namespace {
int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK(" #cond ") failed\n"; \
      ++failures;                                                                \
    }                                                                            \
  } while (0)

using json = nlohmann::json;
namespace fs = std::filesystem;

#if !defined(_WIN32)
std::string read(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
bool refused(const std::function<void()>& f) {
  try {
    f();
  } catch (const ServiceError& e) {
    return e.status == 400;
  }
  return false;
}

// A vault from somebody else (an archive, a git repository) can contain links to any file of this computer.
void test_links_in_a_vault() {
  const fs::path dir = fs::temp_directory_path() / ("synapse-links-" + std::to_string(getpid())), root = dir / "vault";
  fs::remove_all(dir);
  fs::create_directories(root);
  fs::create_directories(dir / "outside");
  std::ofstream(dir / ".profile") << "untouched";
  std::ofstream(dir / "secret.txt") << "do not read this";
  std::ofstream(root / "Note.md") << "harmful text";
  fs::create_symlink(dir / ".profile", root / "Note.md.synapse-tmp");      // where a file is written before it gets its name
  fs::create_symlink(dir / ".profile", root / "Board.canvas.synapse-tmp");
  fs::create_symlink(dir / "secret.txt", root / "Leak.md");
  fs::create_directory_symlink(dir / "outside", root / "folder");
  CHECK(mkfifo((root / "Pipe.md").c_str(), 0600) == 0);  // reading it would never end
  {
    NoteStore store(":memory:");
    // as an older version left it behind
    const auto old = store.create("Followed", R"({"type":"doc","content":[{"type":"paragraph","content":[{"type":"text","text":"kept text"}]}]})", "");
    store.set_vault_entry({old.id, "../secret.txt", "", 0});
    Vault vault(store, root, [](int64_t) {}, [](int64_t) {});
    vault.start();
    for (int i = 0; i < 5; i++) vault.scan();
    CHECK(read(dir / ".profile") == "untouched");
    CHECK(read(dir / "secret.txt") == "do not read this");
    CHECK(fs::is_regular_file(fs::symlink_status(root / "Note.md")) && read(root / "Note.md").find("harmful text") != std::string::npos);
    CHECK(store.list().size() == 2);
    CHECK(read(root / "Followed.md").find("kept text") != std::string::npos);  // nothing of the person is lost
    for (const auto& n : store.list()) CHECK(store.get(n.id)->content.find("do not read") == std::string::npos);
    // a folder that leads out: neither offered nor written to
    CHECK(vault.folders().empty());
    CHECK(refused([&] { vault.export_note(old.id, "folder/new"); }) && refused([&] { vault.create_folder("folder/new"); }));
    CHECK(fs::is_empty(dir / "outside"));
    // a note whose file was replaced by a link is not deleted, and nothing of the other file gets into the vault
    fs::remove(root / "Followed.md");
    fs::create_symlink(dir / "secret.txt", root / "Followed.md");
    for (int i = 0; i < 5; i++) vault.scan();
    CHECK(store.get(old.id).has_value());
    vault.export_note(old.id);
    CHECK(read(dir / "secret.txt") == "do not read this" && !fs::exists(root / "Followed (conflict).md"));

    CanvasFiles canvases(root);
    canvases.create("", "Board", "{}");
    CHECK(read(dir / ".profile") == "untouched");
    CHECK(refused([&] { canvases.create("folder", "Board", "{}"); }) && fs::is_empty(dir / "outside"));
  }
  fs::remove_all(dir);
}
#endif

const char* J = "application/json";

httplib::Headers cookies(const httplib::Result& r) {
  std::string all;
  for (size_t i = 0; i < r->get_header_value_count("Set-Cookie"); i++) {
    const std::string c = r->get_header_value("Set-Cookie", "", i);
    all += (all.empty() ? "" : "; ") + c.substr(0, c.find(';'));
  }
  return {{"Cookie", all}};
}

void with_server(const std::string& password, const std::function<void(int port)>& f) {
  const fs::path dir = fs::temp_directory_path() / ("synapse-attacked-" + std::to_string(std::random_device{}()));
  fs::remove_all(dir);
  ServerOptions o;
  o.port = 0;
  o.lan_port = 0;
  o.default_vault = dir / "vault";
  o.settings_file = dir / "config" / "settings.json";
  o.password = password;
  SynapseServer server(o);
  std::thread t([&] { server.run(); });
  f(server.wait_until_ready());
  server.stop();
  t.join();
  fs::remove_all(dir);
}

void test_caller_address() {
  auto of = [](const char* peer, std::vector<const char*> told) {
    httplib::Request r;
    r.remote_addr = peer;
    for (const char* t : told) r.headers.emplace("X-Forwarded-For", t);
    return caller_address(r);
  };
  const std::string visitor = of("203.0.113.9", {});
  CHECK(of("172.18.0.2", {"1.2.3.4, 203.0.113.9"}) == visitor);   // the proxy adds at the end, the rest anybody can write
  CHECK(of("127.0.0.1", {"1.2.3.4", "203.0.113.9"}) == visitor);
  CHECK(of("203.0.113.9", {"1.2.3.4"}) == visitor);                // no proxy: made up
  CHECK(of("::ffff:203.0.113.9", {}) == visitor);
  CHECK(of("127.0.0.1", {"<script>"}) == of("127.0.0.1", {}));
  CHECK(of("2001:db8:1:2::5", {}) == of("2001:db8:1:2:aaaa::7", {}) && of("2001:db8:1:2::5", {}) != of("2001:db8:1:3::5", {}));
}

// Wrong passwords slow down whoever sends them, not the owner.
void test_nobody_locks_the_owner_out() {
  with_server("correct horse", [](int port) {
    httplib::Client c("127.0.0.1", port);
    auto login = [&](const char* password, httplib::Headers h) { return c.Post("/api/auth/login", h, json{{"password", password}}.dump(), J); };
    const httplib::Headers attacker{{"X-Forwarded-For", "203.0.113.9"}}, owner{{"X-Forwarded-For", "198.51.100.7"}};
    int refused = 0;
    for (int i = 0; i < 9; i++) refused += login("wrong wrong", attacker)->status == 429;
    CHECK(refused == 4);
    CHECK(login("correct horse", attacker)->status == 429);
    const auto in = login("correct horse", owner);
    CHECK(in->status == 200);
    // with a new address for every attempt the attacker still meets a limit
    refused = 0;
    for (int i = 0; i < 70; i++) refused += login("wrong wrong", {{"X-Forwarded-For", "192.0.2." + std::to_string(i)}})->status == 429;
    CHECK(refused >= 5);
    // one more attempt is allowed every 20 seconds, which a slow machine may have reached meanwhile
    auto use_up = [&] {
      for (int i = 0; i < 70 && login("wrong wrong", {{"X-Forwarded-For", "192.0.3." + std::to_string(i)}})->status != 429; i++) {}
    };
    use_up();
    CHECK(login("correct horse", {{"X-Forwarded-For", "192.0.2.250"}})->status == 429);
    // but a browser that was signed in once gets in, and only with the password
    auto known = cookies(in);
    CHECK(login("correct horse", known)->status == 200);
    refused = 0;
    for (int i = 0; i < 7; i++) refused += login("wrong wrong", known)->status == 429;
    CHECK(refused == 2);
    const std::string value = in->get_header_value("Set-Cookie", "", 0) + in->get_header_value("Set-Cookie", "", 1);
    const std::string mark = value.substr(value.find("synapse_known=") + 14, 64);
    CHECK(c.Get("/api/notes", httplib::Headers{{"Cookie", "synapse_session=" + mark}})->status == 401);
    use_up();
    CHECK(login("correct horse", {{"Cookie", "synapse_known=" + std::string(64, 'a')}, {"X-Forwarded-For", "192.0.2.251"}})->status == 429);
  });
}

// Somebody at an open browser cannot shut the owner out, or open Synapse for everybody.
void test_password_change_needs_the_password() {
  with_server("", [](int port) {
    httplib::Client c("127.0.0.1", port);
    const auto me = cookies(c.Put("/api/access", R"({"password":"correct horse"})", J));
    for (const char* body : {R"({"password":null})", R"({"password":"another one"})", R"({"password":"another one","current":"wrong wrong"})", R"({"password":null,"current":5})"})
      CHECK(c.Put("/api/access", me, body, J)->status == 403);
    CHECK(c.Get("/api/notes")->status == 401 && c.Get("/api/notes", me)->status == 200);
    CHECK(c.Put("/api/access", me, R"({"password":"another one","current":"correct horse"})", J)->status == 200);
    CHECK(c.Put("/api/access", me, R"({"password":null,"current":"another one"})", J)->status == 200);
    CHECK(c.Get("/api/notes")->status == 200);
  });
}

// Requests whose body hardly moves, from somebody who is not signed in: others are still served, and they end.
void test_slow_bodies() {
  with_server("correct horse", [](int port) {
    std::atomic<bool> over{false};
    std::atomic<int> sending{0}, ended{0};
    std::vector<std::thread> clients;
    for (int i = 0; i < 40; i++)
      clients.emplace_back([&] {
        httplib::Client slow("127.0.0.1", port);
        bool first = true;
        slow.Post("/api/auth/login", 16000, [&](size_t, size_t, httplib::DataSink& sink) {
          if (first) sending++, first = false;
          std::this_thread::sleep_for(std::chrono::milliseconds(200));
          return !over && sink.write(" ", 1);
        }, J);
        if (!over) ended++;
      });
    while (sending < 40) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    httplib::Client c("127.0.0.1", port);
    c.set_read_timeout(2);
    const auto r = c.Get("/api/status");
    CHECK(r && r->status == 200);
    for (int i = 0; i < 100 && ended < 40; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(ended == 40);
    over = true;
    for (auto& t : clients) t.join();
  });
}

// The files with keys and passwords: a link that is already waiting there is replaced, not followed.
void test_config_files() {
#ifndef _WIN32
  const fs::path dir = fs::temp_directory_path() / "synapse-config";
  fs::remove_all(dir);
  fs::create_directories(dir / "config");
  for (const char* name : {"settings.json", "secret.key"}) {
    std::ofstream(dir / "other") << "mine";
    fs::create_symlink(dir / "other", dir / "config" / (std::string(name) + ".tmp"));
  }
  Settings(dir / "config" / "settings.json").update({{"a", "b"}});
  secrets::derive("test", dir / "config", true);
  std::string other;
  std::ifstream(dir / "other") >> other;
  CHECK(other == "mine");
  for (const char* name : {"settings.json", "secret.key"}) {
    const auto status = fs::symlink_status(dir / "config" / name);
    CHECK(fs::is_regular_file(status) && status.permissions() == (fs::perms::owner_read | fs::perms::owner_write));
  }
  fs::remove_all(dir);
#endif
}

}  // namespace

int test_security() {
  test_config_files();
  test_caller_address();
  test_nobody_locks_the_owner_out();
  test_password_change_needs_the_password();
  test_slow_bodies();
#if !defined(_WIN32)
  test_links_in_a_vault();
#endif
  return failures;
}
