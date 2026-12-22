#include "sync_net.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <mutex>

namespace net {
namespace {

struct Body {
  std::string text;
  size_t max;
};

size_t on_write(char* data, size_t size, size_t n, void* user) {
  auto* b = static_cast<Body*>(user);
  if (b->text.size() + size * n > b->max) return 0;  // aborts the transfer
  try {
    b->text.append(data, size * n);
  } catch (...) {
    return 0;  // an exception must not reach curl, which is C
  }
  return size * n;
}

int on_progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) { return static_cast<const std::atomic<bool>*>(user)->load() ? 1 : 0; }

}  // namespace

std::string clean_url(const std::string& typed) {
  std::string s = typed;
  s.erase(0, s.find_first_not_of(" \t\r\n"));
  s.erase(s.find_last_not_of(" \t\r\n/") + 1);
  if (s.find('\0') != std::string::npos) throw std::invalid_argument("this is not an address");
  if (s.empty() || s.size() > 500) throw std::invalid_argument("no address");
  std::string scheme;
  for (const std::string known : {"https://", "http://"}) {
    std::string start = s.substr(0, known.size());
    std::transform(start.begin(), start.end(), start.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (start == known) scheme = known, s = s.substr(known.size());
  }
  const std::string host = s.substr(0, s.find('/'));
  // letters, digits and what belongs to a host, a port and a path; no user names, no parameters
  const size_t colon = host.rfind(':');
  const bool port = colon == std::string::npos || host.back() == ']' ||
                    (colon > 0 && colon + 1 < host.size() && std::all_of(host.begin() + static_cast<std::ptrdiff_t>(colon) + 1, host.end(), [](unsigned char c) { return std::isdigit(c); }));
  if (host.empty() || !port || !std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c >= 0x80 || std::string(".-_:/[]~").find(static_cast<char>(c)) != std::string::npos; }))
    throw std::invalid_argument("this is not an address");
  if (scheme.empty()) {
    const bool number = std::all_of(host.begin(), host.end(), [](unsigned char c) { return std::isdigit(c) || c == '.' || c == ':'; });
    const bool name = host.find('.') != std::string::npos && host.find(':') == std::string::npos;
    scheme = !number && name ? "https://" : "http://";
  }
  return scheme + s;
}

Answer post(const std::string& url, const std::string& body, const std::map<std::string, std::string>& headers, size_t max_answer, const std::atomic<bool>& cancel) {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  CURL* curl = curl_easy_init();
  if (!curl) throw Unreachable("could not start the request");
  struct curl_slist* list = curl_slist_append(nullptr, "Content-Type: application/octet-stream");
  list = curl_slist_append(list, "Expect:");
  for (const auto& [k, v] : headers) list = curl_slist_append(list, (k + ": " + v).c_str());
  Body answer{"", max_answer};
  char err[CURL_ERROR_SIZE] = {0};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_write);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &answer);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, err);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(&cancel));
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);  // the other device may need a moment to write a page
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 120L);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "Synapse");
  // computers in the home network are not reached through a proxy
  if (url.rfind("http://", 0) == 0) curl_easy_setopt(curl, CURLOPT_PROXY, "");
#ifdef CURLSSLOPT_NATIVE_CA
  curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));  // Windows certificate store
#endif
  const CURLcode rc = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_easy_cleanup(curl);
  curl_slist_free_all(list);
  if (rc != CURLE_OK) throw Unreachable(err[0] ? err : curl_easy_strerror(rc));
  return {status, std::move(answer.text)};
}

}  // namespace net
