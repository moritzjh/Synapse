#pragma once

#include <string>
#include <vector>

// Updates of the desktop app are signed by the maintainer, on a computer of their own: whoever takes over the
// GitHub account can publish files, but not make installed copies of Synapse run them.
//
// The release has a file SIGNATURES.txt, made with scripts/sign-release.html:
//
//   synapse-release 1
//   version 0.4.0
//   file <sha256> Synapse-Setup-0.4.0-windows-x64.exe
//   file …
//   signature <Ed25519 signature of everything above, in hex>
namespace update_signature {

// Public keys whose signature counts, in hex. More than one only while an old key is being replaced. Without any,
// updates are only checked against the checksum of the release.
std::vector<std::string> trusted_keys();

// "" if one of `keys` signed that `file` with this checksum belongs to a version newer than `current`.
// Otherwise a code for the frontend: signature | checksum | old
std::string check(const std::string& text, const std::string& file, const std::string& sha256, const std::string& current, const std::vector<std::string>& keys);

}  // namespace update_signature
