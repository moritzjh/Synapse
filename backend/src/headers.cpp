#include "headers.hpp"

#include <httplib.h>

#include "public_page.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <array>
#include <cstdint>
#include <optional>

namespace {

bool starts_with(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

void replace(httplib::Response& res, const char* name, const std::string& value) {
  res.headers.erase(name);
  res.set_header(name, value);
}

// "https://api.github.com/repos/…" → "https://api.github.com"; "" for anything that does not look like that
std::string origin_of(const std::string& url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos) return "";
  const std::string origin = url.substr(0, url.find('/', scheme + 3));
  return origin.find_first_of(" ;,'\"") == std::string::npos ? origin : "";
}

// Files of the vault's attachments folder. Synapse itself only stores images and PDFs there, but the
// folder may be synced or filled by other apps. Nothing in it may run as a page of ours: an SVG or
// HTML file opened directly would otherwise be able to read and change every note.
void upload_headers(httplib::Response& res) {
  const std::string type = res.get_header_value("Content-Type");
  if (type == "application/pdf") {
    // browsers show PDFs in their own viewer, which refuses to work inside a sandbox
    replace(res, "Content-Security-Policy", "script-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
    return;
  }
  replace(res, "Content-Security-Policy",
          "default-src 'none'; style-src 'unsafe-inline'; img-src 'self' data:; media-src 'self'; frame-ancestors 'none'; sandbox");
  const bool svg = starts_with(type, "image/svg");
  if (!svg && (starts_with(type, "image/") || starts_with(type, "audio/") || starts_with(type, "video/"))) return;
  // An SVG still shows inside a note (<img> never runs scripts), but opening it is a download
  if (!svg) replace(res, "Content-Type", "application/octet-stream");
  replace(res, "Content-Disposition", "attachment");
}

}  // namespace

ResponseHeaders::ResponseHeaders(const std::string& update_feed) {
  const std::string feed = origin_of(update_feed);
  app_csp_ =
      "default-src 'none'; "
      // WebAssembly is the Anki import (SQLite); there is no eval and no inline script
      "script-src 'self' 'wasm-unsafe-eval'; "
      "worker-src 'self'; "
      // KaTeX, Mermaid and TipTap position things with inline styles
      "style-src 'self' 'unsafe-inline'; "
      "font-src 'self' data:; "
      // notes may show images from websites
      "img-src 'self' data: blob: http: https:; "
      "media-src 'self'; "
      "connect-src 'self'" + (feed.empty() ? "" : " " + feed) + "; "
      "manifest-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'";
}

void ResponseHeaders::apply(const httplib::Request& req, httplib::Response& res) const {
  replace(res, "X-Content-Type-Options", "nosniff");
  replace(res, "X-Frame-Options", "DENY");
  replace(res, "Referrer-Policy", "same-origin");
  replace(res, "Cross-Origin-Resource-Policy", "same-origin");  // other websites cannot embed our images
  replace(res, "Permissions-Policy", "camera=(), microphone=(), geolocation=(), display-capture=(), usb=(), serial=(), payment=()");

  const std::string& p = req.path;
  const bool ok = res.status < 400;
  if (PublicPages::owns(p)) {
    replace(res, "Referrer-Policy", "no-referrer");  // a link on the page must not give away the address of the page
    replace(res, "X-Robots-Tag", "noindex, nofollow, noarchive");
    replace(res, "Cache-Control", "no-store");
    if (!res.has_header("Content-Security-Policy")) replace(res, "Content-Security-Policy", "default-src 'none'; frame-ancestors 'none'; sandbox");
    return;
  }
  if (ok && starts_with(p, "/uploads/")) {
    upload_headers(res);
    // asks again each time, so a device that was removed does not keep seeing them
    replace(res, "Cache-Control", "private, no-cache");
  } else if (!ok || starts_with(p, "/api") || starts_with(p, "/mcp")) {
    replace(res, "Content-Security-Policy", "default-src 'none'; frame-ancestors 'none'");
    replace(res, "Cache-Control", "no-store");
  } else {
    replace(res, "Content-Security-Policy", app_csp_);
    // files in assets/ have a hash of their content in the name
    replace(res, "Cache-Control", starts_with(p, "/assets/") ? "public, max-age=31536000, immutable" : "no-cache");
  }
}

bool came_through_https(const httplib::Request& req) {
  const std::string proto = req.get_header_value("X-Forwarded-Proto");
  return proto.substr(0, proto.find(',')) == "https";  // several proxies: "https, http"
}

namespace {

// 16 bytes; IPv4 as ::ffff:a.b.c.d
std::optional<std::array<uint8_t, 16>> parse_address(const std::string& text) {
  std::array<uint8_t, 16> a{};
  if (inet_pton(AF_INET6, text.c_str(), a.data()) == 1) return a;
  a[10] = a[11] = 0xff;
  if (inet_pton(AF_INET, text.c_str(), a.data() + 12) == 1) return a;
  return std::nullopt;
}

bool is_v4(const std::array<uint8_t, 16>& a) {
  for (size_t i = 0; i < 10; i++)
    if (a[i]) return false;
  return a[10] == 0xff && a[11] == 0xff;
}

// where a reverse proxy lives: the same computer, the same network, the network between containers
bool is_private(const std::array<uint8_t, 16>& a) {
  if (is_v4(a)) return a[12] == 127 || a[12] == 10 || (a[12] == 172 && (a[13] & 0xf0) == 16) || (a[12] == 192 && a[13] == 168) || (a[12] == 100 && (a[13] & 0xc0) == 64);
  std::array<uint8_t, 16> loopback{};
  loopback[15] = 1;
  return a == loopback || (a[0] & 0xfe) == 0xfc || (a[0] == 0xfe && (a[1] & 0xc0) == 0x80);
}

}  // namespace

std::string caller_address(const httplib::Request& req) {
  auto a = parse_address(req.remote_addr);
  if (!a) return req.remote_addr;
  // the last of several lines, as proxies may add one of their own
  if (const size_t lines = req.get_header_value_count("X-Forwarded-For"); lines && is_private(*a)) {
    std::string last = req.get_header_value("X-Forwarded-For", "", lines - 1);
    last.erase(0, last.find_last_of(", \t") + 1);
    if (const auto told = parse_address(last)) a = told;
  }
  std::string out;
  static const char* d = "0123456789abcdef";
  for (size_t i = 0; i < (is_v4(*a) ? 16u : 8u); i++) out += {d[(*a)[i] >> 4], d[(*a)[i] & 15]};
  return out;
}
