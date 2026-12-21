#pragma once

#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace httplib {
class Server;
}

// Fixed for the life of the process (command line, environment, desktop app).
struct ServerOptions {
  std::string host = "127.0.0.1";
  int port = 8080;  // 0 = any free port (desktop app)
  std::string db;     // explicit database file; empty = <vault>/.synapse/synapse.db
  std::string vault;  // explicit vault folder; set (or `db` set) = the vault cannot be switched in the app
  std::filesystem::path default_vault = "vault";
  std::filesystem::path settings_file;
  std::string static_dir;  // built frontend, served at /
  std::string model_dir;   // embedding model; empty = no semantic links
  std::string allowed_hosts;
  std::string password;  // SYNAPSE_PASSWORD; empty = none, or the one set in the app
  int lan_port = 47111;  // where paired devices in the same network connect (off by default)
  bool desktop = false;
  // How this copy was installed, for updates: installer, portable (Windows),
  // app (macOS), deb, tarball (Linux), docker, source.
  std::string install = "source";
};

// The whole app behind one HTTP server: REST API, MCP endpoint, uploads and
// the frontend. Used by the `synapse` command and by the desktop app.
//
// Switching the vault in the settings restarts everything on the same port
// (the vault's notes and its database belong together).
class SynapseServer {
 public:
  explicit SynapseServer(ServerOptions opts);
  ~SynapseServer();

  // Serves until stop(). Returns false if the port could not be bound.
  bool run();
  // Thread-safe; makes run() return.
  void stop();
  // Blocks until the server listens; returns its port, or -1 if binding failed.
  int wait_until_ready();

 private:
  bool serve_once(bool& restart);
  void request_restart();

  ServerOptions opts_;
  std::mutex mu_;
  std::condition_variable cv_;
  httplib::Server* current_ = nullptr;
  bool stopping_ = false;
  bool restarting_ = false;
  int bound_port_ = 0;  // 0 = not yet, -1 = failed
};
