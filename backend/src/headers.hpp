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
