// Synapse desktop app: the same server as `synapse`, started in-process, shown
// in a native window that uses the system web view (WebKit on macOS and
// Linux, WebView2 on Windows). No Electron, no bundled browser – a few MB.
//
// Resources are looked up next to the executable:
//   Windows / portable:  synapse.exe, public/, models/, demo/
//   Linux (AppImage):    usr/bin/synapse-desktop, usr/share/synapse/{public,models,demo}
//   macOS (.app):        Contents/MacOS/Synapse, Contents/Resources/{public,models,demo}

#include <webview/webview.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <json.hpp>
#include <memory>
#include <string>
#include <thread>

#include "server.hpp"
#include "settings.hpp"
#include "updater.hpp"
#include "version.hpp"

#if defined(_WIN32)
#include <shellapi.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace {

fs::path executable_dir() {
#if defined(_WIN32)
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  return fs::path(std::wstring(buf, n)).parent_path();
#elif defined(__APPLE__)
  char buf[4096];
  uint32_t size = sizeof buf;
  if (_NSGetExecutablePath(buf, &size) == 0) return fs::canonical(buf).parent_path();
  return fs::current_path();
#else
  std::error_code ec;
  fs::path p = fs::read_symlink("/proc/self/exe", ec);
  return ec ? fs::current_path() : p.parent_path();
#endif
}

fs::path find_resources() {
  fs::path exe = executable_dir();
  for (const fs::path& dir : {exe, exe / ".." / "Resources", exe / ".." / "share" / "synapse", exe / ".." / ".." / "frontend"}) {
    std::error_code ec;
    if (fs::exists(dir / "public" / "index.html", ec)) return fs::weakly_canonical(dir);
    if (fs::exists(dir / "dist" / "index.html", ec)) return fs::weakly_canonical(dir);  // development build
  }
  return exe;
}

std::string first_model(const fs::path& models) {
  std::error_code ec;
  if (!fs::is_directory(models, ec)) return "";
  for (const auto& e : fs::directory_iterator(models, ec))
    if (e.is_directory() && fs::exists(e.path() / "model.onnx")) return paths::str(e.path());
  return "";
}

#if defined(_WIN32)
// The title bar and the taskbar take the window's icons, not the .exe's: set both sizes
// from the icon resource (1, see synapse.rc).
void set_window_icon(void* window) {
  HINSTANCE inst = GetModuleHandleW(nullptr);
  auto load = [&](int w, int h) { return static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, w, h, LR_DEFAULTCOLOR)); };
  HWND hwnd = static_cast<HWND>(window);
  if (HICON icon_sm = load(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON)))
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_sm));
  if (HICON icon_lg = load(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON)))
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_lg));
}
#endif

void open_external(const std::string& url) {
  if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0 && url.rfind("mailto:", 0) != 0) return;
#if defined(_WIN32)
  std::wstring w(url.begin(), url.end());
  ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
  // the URL is passed as one argument, never through a shell
  std::thread([url] {
#if defined(__APPLE__)
    const char* opener = "/usr/bin/open";
#else
    const char* opener = "xdg-open";
#endif
    std::string cmd;
    for (char c : url)
      if (c == '\'') cmd += "%27";
      else cmd += c;
    cmd = std::string(opener) + " '" + cmd + "' >/dev/null 2>&1";
    int rc = std::system(cmd.c_str());
    (void)rc;
  }).detach();
#endif
}

// First start: put the demo notes into the new vault so there is something to explore.
void seed_demo(const fs::path& resources, const fs::path& settings_file) {
  std::error_code ec;
  if (fs::exists(settings_file, ec)) return;
  fs::path vault = paths::default_vault();
  if (fs::exists(vault, ec) || !fs::is_directory(resources / "demo", ec)) return;
  fs::create_directories(vault, ec);
  fs::copy(resources / "demo", vault, fs::copy_options::recursive, ec);
}

int run() {
  fs::path res = find_resources();
  ServerOptions o;
  o.host = "127.0.0.1";
  o.port = 47110;  // fixed, so MCP clients can be pointed at it; another free port if taken
  if (const char* p = std::getenv("SYNAPSE_PORT")) o.port = std::atoi(p);
  o.desktop = true;
  o.install = updater::install_kind(executable_dir());
  o.default_vault = paths::default_vault();
  o.settings_file = paths::config_dir() / "settings.json";
  o.static_dir = paths::str(fs::exists(res / "public") ? res / "public" : res / "dist");
  o.model_dir = first_model(res / "models");
  seed_demo(res, o.settings_file);

  auto server = std::make_unique<SynapseServer>(o);
  std::thread thread([&] { server->run(); });
  int port = server->wait_until_ready();
  if (port < 0) {  // port taken (second instance or another app): any free port
    thread.join();
    o.port = 0;
    server = std::make_unique<SynapseServer>(o);
    thread = std::thread([&] { server->run(); });
    port = server->wait_until_ready();
  }
  if (port < 0) {
    std::cerr << "Synapse could not start its local server\n";
    thread.join();
    return 1;
  }

  std::thread update_thread;
  {
    webview::webview w(std::getenv("SYNAPSE_DEVTOOLS") != nullptr, nullptr);
    w.set_title("Synapse");
#if defined(_WIN32)
    if (auto hwnd = w.window(); hwnd.ok()) set_window_icon(hwnd.value());
#endif
    w.set_size(1320, 860, WEBVIEW_HINT_NONE);
    w.set_size(720, 480, WEBVIEW_HINT_MIN);
    w.init("window.__SYNAPSE_DESKTOP__ = true;");
    w.bind("synapseOpenExternal", [](const std::string& args) -> std::string {
      // args is a JSON array: ["https://…"]
      size_t a = args.find('"'), b = args.rfind('"');
      if (a != std::string::npos && b > a) open_external(args.substr(a + 1, b - a - 1));
      return "null";
    });
    // ["<download url>", "sha256:<digest>"] → downloads and checks the update, then closes
    // the window; finish() below starts the new version. Rejects with an error code.
    w.bind(
        "synapseInstallUpdate",
        [&](const std::string& id, const std::string& req, void*) {
          if (update_thread.joinable()) {
            w.resolve(id, 1, nlohmann::json("busy").dump());
            return;
          }
          std::string url, digest;
          try {
            auto args = nlohmann::json::parse(req);
            url = args.at(0).get<std::string>();
            digest = args.size() > 1 && args[1].is_string() ? args[1].get<std::string>() : "";
          } catch (...) {
            w.resolve(id, 1, nlohmann::json("url").dump());
            return;
          }
          update_thread = std::thread([&w, id, url, digest] {
            std::string err = updater::prepare(url, digest);
            if (!err.empty()) {
              w.resolve(id, 1, nlohmann::json(err).dump());
              return;
            }
            w.resolve(id, 0, "true");
            w.dispatch([&w] { w.terminate(); });
          });
        },
        nullptr);
    w.navigate("http://127.0.0.1:" + std::to_string(port) + "/");
    w.run();
    if (update_thread.joinable()) update_thread.join();  // closed during a download: finish it
  }
  server->stop();
  thread.join();
  updater::finish();
  return 0;
}

}  // namespace

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return run(); }
#else
int main() { return run(); }
#endif
