#include "public_page.hpp"

#include <httplib.h>

#include <algorithm>

#include "headers.hpp"
#include "shares.hpp"

namespace {

// Per address and for everybody together. A class in the same school, or behind a proxy that does not say who is
// calling, has one address, so all of them opening a link at the same moment have to fit into one bucket.
constexpr double kPerVisitor = 3, kVisitorBurst = 200, kTogether = 20, kTogetherBurst = 600;
constexpr size_t kMaxForm = 4096;

// No scripts, no requests to anywhere, not in a frame. The sandbox gives the page an origin of its own,
// so even a mistake in it could not touch the app that lives at the same address.
constexpr const char* kPagePolicy =
    "default-src 'none'; style-src 'unsafe-inline'; img-src data:; font-src data:; base-uri 'none'; form-action 'none'; "
    "frame-ancestors 'none'; sandbox allow-popups allow-popups-to-escape-sandbox";
constexpr const char* kFormPolicy =
    "default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'; sandbox allow-forms";

bool is_token(const std::string& s) {
  return s.size() == Shares::kTokenSize && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

void send(httplib::Response& res, int status, const std::string& html, const char* policy) {
  res.status = status;
  res.set_header("Content-Security-Policy", policy);
  res.set_content(html, "text/html; charset=utf-8");
}

// Never contains anything from the request or about the page.
std::string message(const httplib::Request& req, const char* de_title, const char* en_title, const char* de, const char* en, bool form) {
  const bool german = req.get_header_value("Accept-Language").rfind("de", 0) == 0;
  const std::string title = german ? de_title : en_title, text = german ? de : en;
  std::string out =
      "<!doctype html><html lang=\"" + std::string(german ? "de" : "en") + "\"><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<meta name=\"robots\" content=\"noindex,nofollow\"><title>" + title + "</title><style>"
      ":root{color-scheme:light dark;font:16px/1.55 system-ui,sans-serif}body{margin:0;min-height:90vh;display:grid;place-items:center;padding:16px}"
      "main{max-width:340px;width:100%}h1{font-size:21px;margin:0 0 8px}p{margin:0 0 16px;opacity:.75}"
      "input,button{box-sizing:border-box;width:100%;font:inherit;padding:10px 12px;border-radius:8px;border:1px solid #8886;margin:0 0 10px}"
      "button{background:#2f6fdf;color:#fff;border-color:#2f6fdf;cursor:pointer}</style><main><h1>" + title + "</h1><p>" + text + "</p>";
  if (form)
    out += std::string("<form method=\"post\"><input type=\"password\" name=\"password\" required maxlength=\"200\" autocomplete=\"off\" aria-label=\"") + (german ? "Passwort" : "Password") + "\"><button>" +
           (german ? "Öffnen" : "Open") + "</button></form>";
  return out + "</main></html>";
}

}  // namespace

bool PublicPages::owns(const std::string& path) { return path == "/p" || path.rfind("/p/", 0) == 0; }

bool PublicPages::Bucket::take(double per_second, double size) {
  const auto now = std::chrono::steady_clock::now();
  left = std::min(size, left + std::chrono::duration<double>(now - at).count() * per_second);
  at = now;
  if (left < 1) return false;
  left -= 1;
  return true;
}

bool PublicPages::too_fast(const std::string& address) {
  std::lock_guard lock(mu_);
  if (visitors_.size() > 10000) visitors_.clear();  // strangers must not fill the memory
  auto it = visitors_.try_emplace(address, Bucket{kVisitorBurst, std::chrono::steady_clock::now()}).first;
  // first the visitor's own, so that one of them cannot use up what is there for all
  return !it->second.take(kPerVisitor, kVisitorBurst) || !all_.take(kTogether, kTogetherBurst);
}

bool PublicPages::answer(const httplib::Request& req, httplib::Response& res) {
  const std::string token = req.path.size() > 3 ? req.path.substr(3) : "";
  const bool read = req.method == "GET" || req.method == "HEAD";
  if (!read) res.set_header("Connection", "close");  // the body was not read
  if (too_fast(caller_address(req))) {
    res.set_header("Retry-After", "10");
    send(res, 429, message(req, "Einen Moment", "One moment", "Zu viele Aufrufe. Bitte gleich noch einmal versuchen.", "Too many requests. Please try again shortly.", false), kFormPolicy);
    return true;
  }
  if (req.method == "POST" && is_token(token) && allowed_()) {
    if (!req.has_header("Transfer-Encoding") && req.has_header("Content-Length") && req.get_header_value_u64("Content-Length") <= kMaxForm &&
        req.get_header_value("Content-Type").rfind("application/x-www-form-urlencoded", 0) == 0) {
      res.headers.erase("Connection");
      return false;
    }
    send(res, 413, message(req, "Nicht möglich", "Not possible", "Diese Anfrage wird nicht angenommen.", "This request is not accepted.", false), kFormPolicy);
    return true;
  }
  show(req, res, nullptr);
  return true;
}

void PublicPages::check_password(const httplib::Request& req, httplib::Response& res) {
  const std::string password = req.get_param_value("password");
  show(req, res, &password);
}

void PublicPages::show(const httplib::Request& req, httplib::Response& res, const std::string* password) {
  const std::string token = req.path.size() > 3 ? req.path.substr(3) : "";
  const bool fits = req.method == "GET" || req.method == "HEAD" || password;
  std::string html;
  const auto result = fits && is_token(token) && allowed_() ? shares_.open(token, password, html) : Shares::Result::None;
  switch (result) {
    case Shares::Result::Ok:
      return send(res, 200, html, kPagePolicy);
    case Shares::Result::NeedsPassword:
      return send(res, 200, message(req, "Geschützte Seite", "Protected page", "Gib das Passwort ein, das du mit dem Link bekommen hast.", "Enter the password you got with the link.", true), kFormPolicy);
    case Shares::Result::WrongPassword:
      return send(res, 403, message(req, "Geschützte Seite", "Protected page", "Das Passwort stimmt nicht.", "This password is not right.", true), kFormPolicy);
    case Shares::Result::TooManyTries:
      res.set_header("Retry-After", "60");
      return send(res, 429, message(req, "Geschützte Seite", "Protected page", "Zu viele Versuche. Warte kurz und versuche es dann noch einmal.", "Too many attempts. Wait a moment and try again.", true), kFormPolicy);
    case Shares::Result::None:
      break;
  }
  // the same for links that never existed, were removed, have ended or are switched off
  send(res, 404, message(req, "Seite nicht gefunden", "Page not found", "Diese Seite gibt es nicht oder sie wird nicht mehr geteilt.", "This page does not exist or is no longer shared.", false), kFormPolicy);
}
