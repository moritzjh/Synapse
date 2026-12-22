#pragma once

#include <filesystem>
#include <string>

// In-app updates for the desktop app.
//
// The frontend finds the newest release (GitHub API) and passes the download
// URL and its SHA-256 digest to prepare(). That downloads the package, checks
// the digest and the signature (update_signature.hpp) and gets everything ready; once the window is closed, finish()
// swaps in the new version and starts it again:
//
//   Windows (installer)  runs the Inno Setup installer silently, which restarts Synapse
//   macOS (.app)         replaces the app bundle in place, then reopens it
//   Linux (.deb)         installs the package with pkexec (system password prompt)
//
// Portable copies (Windows zip, Linux tar.gz) are not updated in place; the
// frontend links to the release page instead.
namespace updater {

// installer | portable | app | deb | tarball
std::string install_kind(const std::filesystem::path& executable_dir);

// Blocking (run it in a thread). Returns "" on success, otherwise an error
// code for the frontend, optionally followed by ": detail".
//   url, checksum, unsigned, signature, old, download, not-writable, cancelled, unsupported, install
std::string prepare(const std::string& url, const std::string& sha256);

// After the window closed and the server stopped: start the installer or the
// new app. Does nothing unless prepare() succeeded.
void finish();

}  // namespace updater
