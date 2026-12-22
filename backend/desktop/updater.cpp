#include "updater.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <system_error>
#include <vector>

#include "secrets.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include "update_signature.hpp"
#include "version.hpp"

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#include <urlmon.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace updater {
namespace {

std::mutex mu;
fs::path prepared;  // installer (Windows), staged app (macOS), or the installed binary (Linux)
fs::path target;    // macOS: the app bundle that gets replaced

fs::path exe_dir;

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// Only release downloads of this project. SYNAPSE_UPDATE_DOWNLOADS adds another
// prefix, for testing with a local server.
bool allowed_url(const std::string& url) {
  if (url.find("..") != std::string::npos) return false;
  for (char c : url)
    if (static_cast<unsigned char>(c) <= ' ' || c == '"' || c == '\'' || c == '\\' || c == '`') return false;
  std::vector<std::string> prefixes = {"https://github.com/moritzjh/synapse/releases/download/"};
  if (const char* extra = std::getenv("SYNAPSE_UPDATE_DOWNLOADS"); extra && *extra) prefixes.push_back(lower(extra));
  std::string u = lower(url);
  return std::any_of(prefixes.begin(), prefixes.end(), [&](const std::string& p) { return u.rfind(p, 0) == 0 && u.size() > p.size(); });
}

std::string file_name(const std::string& url) {
  std::string name = url.substr(url.rfind('/') + 1);
  for (char c : name)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') return "";
  return name;
}

bool ends_with(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && lower(s).compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

#if !defined(_WIN32)
// Runs a program (no shell) and waits. Returns its exit code, -1 if it could not be started.
int run(const std::vector<std::string>& args) {
  std::vector<char*> argv;
  for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  pid_t pid;
  if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0) return -1;
  int status = 0;
  while (waitpid(pid, &status, 0) < 0)
    if (errno != EINTR) return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool have(const char* program) { return run({"sh", "-c", std::string("command -v ") + program + " >/dev/null 2>&1"}) == 0; }

// Starts `sh -c script sh args…` detached from this process, so it outlives it.
void spawn_detached(const std::string& script, const std::vector<std::string>& args) {
  pid_t child = fork();
  if (child < 0) return;
  if (child == 0) {
    setsid();
    if (fork() != 0) _exit(0);
    for (int fd = 3; fd < 1024; fd++) close(fd);
    std::vector<std::string> all = {"sh", "-c", script, "sh"};
    all.insert(all.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& a : all) argv.push_back(a.data());
    argv.push_back(nullptr);
    execv("/bin/sh", argv.data());
    _exit(127);
  }
  int status;
  waitpid(child, &status, 0);
}
#endif

std::string download(const std::string& url, const fs::path& out) {
  std::error_code ec;
  fs::remove(out, ec);
#if defined(_WIN32)
  std::wstring wurl(url.begin(), url.end());  // checked: ASCII only
  HRESULT hr = URLDownloadToFileW(nullptr, wurl.c_str(), out.wstring().c_str(), 0, nullptr);
  if (FAILED(hr)) return "download: error " + std::to_string(static_cast<long>(hr));
#else
  std::string file = paths::str(out);
  int rc = have("curl") ? run({"curl", "-fsSL", "--retry", "2", "--proto-redir", "=https", "-o", file, url})
           : have("wget") ? run({"wget", "-q", "-O", file, url})
                          : -1;
  if (rc != 0) return rc == -1 ? "download: curl or wget is needed" : "download: exit code " + std::to_string(rc);
#endif
  if (!fs::exists(out, ec) || fs::file_size(out, ec) == 0) return "download";
  return "";
}

}  // namespace

std::string install_kind(const fs::path& dir) {
  exe_dir = dir;
  std::error_code ec;
#if defined(_WIN32)
  return fs::exists(dir / "unins000.exe", ec) ? "installer" : "portable";
#elif defined(__APPLE__)
  return dir.parent_path().parent_path().extension() == ".app" ? "app" : "portable";
#else
  return dir == "/usr/bin" ? "deb" : "tarball";
#endif
}

std::string prepare(const std::string& url, const std::string& sha256) {
  std::lock_guard lock(mu);
  prepared.clear();
  if (!allowed_url(url)) return "url";
  std::string name = file_name(url);
  if (name.empty()) return "url";
  std::string expected = lower(sha256.rfind("sha256:", 0) == 0 ? sha256.substr(7) : sha256);
  if (expected.size() != 64) return "checksum: missing";

  std::string kind = install_kind(exe_dir);
#if defined(_WIN32)
  if (kind != "installer" || !ends_with(name, ".exe")) return "unsupported";
#elif defined(__APPLE__)
  if (kind != "app" || !ends_with(name, ".dmg")) return "unsupported";
#else
  if (kind != "deb" || !ends_with(name, ".deb")) return "unsupported";
#endif

  std::error_code ec;
  const fs::path temp = fs::temp_directory_path(ec);
  for (fs::directory_iterator it(temp, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code ignored;  // what is left of earlier updates
    if (paths::str(it->path().filename()).rfind("synapse-update", 0) == 0) fs::remove_all(it->path(), ignored);
  }
  // Everybody on the computer may write into the folder for temporary files. The file is checked here and installed
  // as root afterwards, so it must be in a new folder that nobody else could make or change.
  std::ostringstream id;
  for (unsigned char c : secrets::random_bytes(16)) id << std::hex << static_cast<int>(c);
  fs::path dir = temp / ("synapse-update-" + id.str());
  if (!fs::create_directory(dir, ec) || ec) return "download: no folder";
  fs::permissions(dir, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec, ec);
  if (ec) return "download: no folder";
  fs::path file = dir / name;
  if (std::string err = download(url, file); !err.empty()) return err;
  if (Sha256::of_file(file) != expected) {
    fs::remove(file, ec);
    return "checksum";
  }
  if (const auto keys = update_signature::trusted_keys(); !keys.empty()) {
    const fs::path list = dir / "SIGNATURES.txt";
    std::string text;
    if (download(url.substr(0, url.rfind('/') + 1) + "SIGNATURES.txt", list).empty()) {
      std::ifstream in(list, std::ios::binary);
      text.assign(std::istreambuf_iterator<char>(in), {});
    }
    const std::string err = text.empty() ? "unsigned" : update_signature::check(text, name, expected, SYNAPSE_VERSION, keys);
    if (!err.empty()) {
      fs::remove(file, ec);
      return err == "checksum" ? "signature" : err;
    }
  }

#if defined(_WIN32)
  prepared = file;
  return "";
#elif defined(__APPLE__)
  // Copy the new app next to the current one (same volume, so the swap is a rename).
  fs::path app = fs::weakly_canonical(exe_dir / ".." / "..");
  fs::path parent = app.parent_path();
  if (access(paths::str(parent).c_str(), W_OK) != 0 || access(paths::str(app).c_str(), W_OK) != 0) return "not-writable";
  fs::path mount = dir / "mnt";
  fs::create_directories(mount, ec);
  if (run({"hdiutil", "attach", "-nobrowse", "-readonly", "-noautoopen", "-mountpoint", paths::str(mount), paths::str(file)}) != 0)
    return "install: could not open the disk image";
  fs::path staged = parent / ".Synapse-update.app";
  fs::remove_all(staged, ec);
  int rc = run({"ditto", paths::str(mount / "Synapse.app"), paths::str(staged)});
  run({"hdiutil", "detach", "-quiet", paths::str(mount)});
  if (rc != 0 || !fs::exists(staged / "Contents" / "MacOS" / "Synapse", ec)) {
    fs::remove_all(staged, ec);
    return "install: could not copy the new app";
  }
  run({"xattr", "-cr", paths::str(staged)});
  prepared = staged;
  target = app;
  return "";
#else
  if (!have("pkexec")) return "unsupported: pkexec";
  // pkexec shows the system password prompt; 126/127 = dismissed or not allowed
  int rc = run({"pkexec", "apt-get", "install", "-y", "--allow-downgrades", paths::str(file)});
  if (rc == 126 || rc == 127) return "cancelled";
  if (rc != 0) return "install: apt-get exit code " + std::to_string(rc);
  prepared = "/usr/bin/synapse-desktop";
  return "";
#endif
}

void finish() {
  std::lock_guard lock(mu);
  if (prepared.empty()) return;
#if defined(_WIN32)
  // The installer replaces the files and starts Synapse again ([Run] … Check: WizardSilent).
  ShellExecuteW(nullptr, L"open", prepared.wstring().c_str(), L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS", nullptr,
                SW_SHOWNORMAL);
#elif defined(__APPLE__)
  // Wait until this process is gone, swap the bundles (keeping the old one if anything fails), reopen.
  const char* script =
      "while kill -0 \"$1\" 2>/dev/null; do sleep 0.2; done\n"
      "if mv \"$2\" \"$4\" && mv \"$3\" \"$2\"; then rm -rf \"$4\"; else [ -e \"$2\" ] || mv \"$4\" \"$2\"; fi\n"
      "open \"$2\"\n";
  fs::path old = target.parent_path() / ".Synapse-old.app";
  spawn_detached(script, {std::to_string(getpid()), paths::str(target), paths::str(prepared), paths::str(old)});
#else
  const char* script = "while kill -0 \"$1\" 2>/dev/null; do sleep 0.2; done\nexec \"$2\"\n";
  spawn_detached(script, {std::to_string(getpid()), paths::str(prepared)});
#endif
  prepared.clear();
}

}  // namespace updater
