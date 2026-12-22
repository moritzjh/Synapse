#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <string>

class Shares;
namespace httplib {
struct Request;
struct Response;
}  // namespace httplib

// The only way to anything of a note without signing in: GET /p/<token> shows one published page, POST
// with a password opens a protected one. This class gets the store of published pages and nothing else;
// it cannot reach notes, files, settings or the login. Everything below /p/ ends here, whatever it is.
class PublicPages {
 public:
  // `allowed` is asked for every request: false without a password on the server.
  PublicPages(Shares& shares, std::function<bool()> allowed) : shares_(shares), allowed_(std::move(allowed)) {}

  static bool owns(const std::string& path);
  static constexpr const char* kRoute = "/p/([0-9a-f]{48})";

  // Called before anything else looks at a request that owns() is true for. Returns false for the one
  // request that goes on to the route: a small form with a password.
  bool answer(const httplib::Request& req, httplib::Response& res);
  void check_password(const httplib::Request& req, httplib::Response& res);

 private:
  bool too_fast(const std::string& address);
  void show(const httplib::Request& req, httplib::Response& res, const std::string* password);

  // Tokens drip into a bucket, every request takes one.
  struct Bucket {
    double left;
    std::chrono::steady_clock::time_point at;
    bool take(double per_second, double size);
  };
  Shares& shares_;
  std::function<bool()> allowed_;
  std::mutex mu_;
  std::map<std::string, Bucket> visitors_;
  Bucket all_{600, std::chrono::steady_clock::now()};
};
