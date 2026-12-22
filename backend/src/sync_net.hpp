#pragma once

#include <atomic>
#include <map>
#include <stdexcept>
#include <string>

// Requests of device sync to the other device. Only carries bytes; what is in them is encrypted
// before (sync_noise.hpp), so plain HTTP in the home network is as good as HTTPS.
namespace net {

struct Unreachable : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Answer {
  long status = 0;
  std::string body;
};

// "192.168.1.20:47111" → "http://192.168.1.20:47111", "notes.example.com/" → "https://notes.example.com".
// Throws std::invalid_argument for anything that is not such an address.
std::string clean_url(const std::string& typed);

// Throws Unreachable. `cancel` ends a running request, e.g. when the app is closed.
Answer post(const std::string& url, const std::string& body, const std::map<std::string, std::string>& headers, size_t max_answer, const std::atomic<bool>& cancel);

}  // namespace net
