#pragma once

#include <string>

namespace httplib {
struct Request;
struct Response;
}  // namespace httplib

// What browsers are told about every answer: which scripts may run (none but our own), what may be
// kept in the cache, and that files from the vault are only ever data.
class ResponseHeaders {
 public:
  // `update_feed`: the one address besides our own the page itself may ask (Settings → Updates).
  explicit ResponseHeaders(const std::string& update_feed);

  // Called for every response just before it is sent, errors included.
  void apply(const httplib::Request& req, httplib::Response& res) const;

 private:
  std::string app_csp_;
};

// "https" if a proxy in front of us received this request encrypted. Only good for things that
// concern the caller alone (their own cookie): anybody can send this header.
bool came_through_https(const httplib::Request& req);

// Who is calling, to slow down whoever tries too often. Behind a proxy that is the address the proxy itself noted, the
// last one in X-Forwarded-For. A direct caller from the internet cannot make one up, somebody in the same network can: so
// there always has to be a limit for everybody together, too. Of an IPv6 address only the network counts (/64).
std::string caller_address(const httplib::Request& req);
