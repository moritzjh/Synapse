// `synapse` – the server (Docker, self-hosting, development).
//
//   synapse                 → http://127.0.0.1:8080, vault from the settings (default ./vault)
//   synapse notes.db        → explicit database file
//   synapse mcp [url]       → stdio MCP bridge for Claude Desktop & co.
//
// Environment: PORT, SYNAPSE_HOST, SYNAPSE_DB, SYNAPSE_VAULT, SYNAPSE_MODEL,
// SYNAPSE_STATIC, SYNAPSE_ALLOWED_HOSTS, SYNAPSE_CONFIG_DIR, SYNAPSE_PASSWORD,
// SYNAPSE_LAN_PORT; for `synapse mcp` also SYNAPSE_TOKEN (access key of a server with a password).

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "access.hpp"
#include "mcp.hpp"
#include "server.hpp"
#include "settings.hpp"

namespace fs = std::filesystem;

namespace {

std::string env(const char* name, const std::string& fallback = "") {
  const char* v = std::getenv(name);
  return v && *v ? v : fallback;
}

#ifdef _WIN32
SynapseServer* g_server = nullptr;
#endif

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  int port = std::stoi(env("PORT", "8080"));

  if (!args.empty() && args[0] == "mcp") {
    // the key of this machine only ever goes to this machine
    std::string token = env("SYNAPSE_TOKEN");
    if (token.empty() && args.size() == 1) token = local_token(paths::config_dir(), false);
    return run_mcp_stdio_bridge(args.size() > 1 ? args[1] : "http://127.0.0.1:" + std::to_string(port), token);
  }

  ServerOptions o;
  o.host = env("SYNAPSE_HOST", "127.0.0.1");
  o.port = port;
  o.db = !args.empty() ? args[0] : env("SYNAPSE_DB");
  o.vault = env("SYNAPSE_VAULT");
  o.static_dir = env("SYNAPSE_STATIC");
  o.model_dir = env("SYNAPSE_MODEL");
  if (o.model_dir.empty()) std::cout << "semantic links disabled (set SYNAPSE_MODEL to a model directory)\n";
  o.allowed_hosts = env("SYNAPSE_ALLOWED_HOSTS");
  o.password = env("SYNAPSE_PASSWORD");
  o.lan_port = std::stoi(env("SYNAPSE_LAN_PORT", std::to_string(o.lan_port)));
  o.install = env("SYNAPSE_INSTALL", "source");  // "docker" in the image
  o.settings_file = paths::config_dir() / "settings.json";
  // Before 0.2 the database always was ./synapse.db – keep using it if it is there.
  std::error_code ec;
  if (o.db.empty() && fs::exists("synapse.db", ec)) o.db = "synapse.db";

  SynapseServer server(o);

#ifndef _WIN32
  // SIGINT/SIGTERM (Ctrl+C, `docker stop`) are handled by a dedicated thread so the
  // server shuts down cleanly and the database is closed properly.
  sigset_t stop_signals;
  sigemptyset(&stop_signals);
  sigaddset(&stop_signals, SIGINT);
  sigaddset(&stop_signals, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);
  std::thread([&server, stop_signals] {
    int sig = 0;
    sigwait(&stop_signals, &sig);
    std::cout << "shutting down" << std::endl;
    server.stop();
  }).detach();
#else
  g_server = &server;
  std::signal(SIGINT, [](int) {
    if (g_server) g_server->stop();
  });
#endif

  return server.run() ? 0 : 1;
}
