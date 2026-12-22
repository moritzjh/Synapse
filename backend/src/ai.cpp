#include "ai.hpp"
#include "markdown.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <initializer_list>
#include <map>
#include <mutex>
#include <set>

using json = nlohmann::json;

namespace ai {
namespace {

struct Defaults {
  const char* base_url;
  const char* model;
  bool key;
};

const std::map<std::string, Defaults> kProviders = {
    {"openai", {"https://api.openai.com/v1", "gpt-5-mini", true}},
    {"anthropic", {"https://api.anthropic.com", "claude-opus-5-5", true}},
    {"gemini", {"https://generativelanguage.googleapis.com/v1beta/openai", "gemini-2.5-flash", true}},
    {"openrouter", {"https://openrouter.ai/api/v1", "openrouter/auto", true}},
    {"mistral", {"https://api.mistral.ai/v1", "mistral-small-latest", true}},
    {"ollama", {"http://localhost:11434/v1", "llama3.2", false}},
    {"custom", {"http://localhost:1234/v1", "", false}},
};

// Claude models that accept the server-side refusal fallback ("default" picks the model).
const std::set<std::string> kFallbackModels = {"claude-fable-5-2", "claude-fable-5-1", "claude-opus-5-5", "claude-opus-5", "claude-sonnet-5-5"};

void global_init() {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

// Collects the response; for a successful response splits Server-Sent Events
// into `data:` payloads, otherwise keeps the body for the error message.
struct Stream {
  CURL* curl = nullptr;
  std::string buffer;
  std::string error_body;
  bool http_ok = false;
  bool checked = false;
  bool cancelled = false;
  std::function<bool(const std::string& data)> on_data;
};

size_t on_write(char* ptr, size_t size, size_t n, void* user) {
  auto* s = static_cast<Stream*>(user);
  size_t len = size * n;
  if (!s->checked) {
    long code = 0;
    curl_easy_getinfo(s->curl, CURLINFO_RESPONSE_CODE, &code);
    s->http_ok = code >= 200 && code < 300;
    s->checked = true;
  }
  if (!s->http_ok) {
    if (s->error_body.size() < 20000) s->error_body.append(ptr, len);
    return len;
  }
  s->buffer.append(ptr, len);
  size_t nl;
  while ((nl = s->buffer.find('\n')) != std::string::npos) {
    std::string line = s->buffer.substr(0, nl);
    s->buffer.erase(0, nl + 1);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("data:", 0) != 0) continue;
    std::string data = line.substr(line.size() > 5 && line[5] == ' ' ? 6 : 5);
    if (data.empty() || data == "[DONE]") continue;
    if (!s->on_data(data)) {
      s->cancelled = true;
      return 0;  // aborts the transfer
    }
  }
  return s->buffer.size() < 16 * 1024 * 1024 ? len : 0;  // a line without end
}

// Some servers repeat the key they did not like; the answer also goes to paired devices.
std::string hide(std::string text, const std::string& key) {
  if (key.size() < 6) return text;
  for (size_t at = 0; (at = text.find(key, at)) != std::string::npos;) text.replace(at, key.size(), "…");
  return text;
}

std::string error_message(long status, const std::string& body) {
  std::string detail = body;
  try {
    json j = json::parse(body);
    if (nested_deeper(j, 50)) j = nullptr;
    if (j.is_array() && !j.empty()) j = j[0];  // Gemini wraps errors in an array
    if (j.contains("error")) {
      const json& e = j["error"];
      detail = e.is_object() ? e.value("message", e.dump()) : e.is_string() ? e.get<std::string>() : e.dump();
    } else if (j.contains("message") && j["message"].is_string()) {
      detail = j["message"];
    }
  } catch (...) {
  }
  if (detail.size() > 400) detail = detail.substr(0, 400) + "…";
  if (status == 401 || status == 403) return "The provider rejected the key (" + std::to_string(status) + "): " + detail;
  return std::to_string(status) + ": " + detail;
}

}  // namespace

bool needs_key(const std::string& provider) {
  auto it = kProviders.find(provider);
  return it != kProviders.end() && it->second.key;
}

Config resolved(Config c) {
  auto it = kProviders.find(c.provider);
  if (it == kProviders.end()) return Config{};
  if (c.base_url.empty()) c.base_url = it->second.base_url;
  while (!c.base_url.empty() && c.base_url.back() == '/') c.base_url.pop_back();
  if (c.model.empty()) c.model = it->second.model;
  return c;
}

std::string server_of(const Config& raw) {
  const std::string url = resolved(raw).base_url;
  const size_t scheme = url.find("://");
  std::string out = url.substr(0, scheme == std::string::npos ? url.size() : url.find_first_of("/?#", scheme + 3));
  for (char& c : out) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  return out;
}

std::string without_login(const std::string& url) {
  const size_t scheme = url.find("://"), from = scheme == std::string::npos ? 0 : scheme + 3;
  const size_t at = url.substr(0, url.find_first_of("/?#", from)).rfind('@');
  return at == std::string::npos ? url : url.substr(0, from) + url.substr(at + 1);
}

std::string problem_kind(const std::string& provider, long status, const std::string& message) {
  std::string m = message;
  for (char& c : m) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  auto has = [&](std::initializer_list<const char*> words) {
    return std::any_of(words.begin(), words.end(), [&](const char* w) { return m.find(w) != std::string::npos; });
  };
  // Google says "exceeded your current quota … billing" for its free allowance too, which comes back by itself
  if (provider == "gemini" && status == 429) return "limit";
  if (status == 402 || has({"insufficient_quota", "exceeded your current quota", "credit balance", "insufficient credit", "insufficient balance", "insufficient funds",
                            "requires more credits", "billing_hard_limit", "billing_error"}))
    return "credit";
  if (status == 429 || has({"rate limit", "rate_limit", "too many requests"})) return "limit";
  if (status == 401 || status == 403 || has({"api key not valid", "invalid api key", "invalid_api_key", "incorrect api key"})) return "key";
  if (status == 413 || has({"context length", "context_length", "maximum context", "prompt is too long", "too many tokens"})) return "long";
  if (status == 404 || has({"model_not_found", "not a valid model", "invalid model"})) return "model";
  if (status >= 500 || has({"overloaded"})) return "busy";
  return "other";
}

Problem chat(const Config& raw, const Request& r, const std::function<bool(const std::string&)>& on_text) {
  Config c = resolved(raw);
  if (c.provider.empty()) return {"No AI provider is set up.", "other"};
  if (c.model.empty()) return {"No model is set.", "model"};
  if (needs_key(c.provider) && c.key.empty()) return {"No API key is saved.", "key"};
  if (c.base_url.rfind("https://", 0) != 0 && c.base_url.rfind("http://", 0) != 0) return {"The base URL must start with http:// or https://", "other"};
  global_init();

  const bool anthropic = c.provider == "anthropic";
  std::string url;
  json body;
  struct curl_slist* headers = curl_slist_append(nullptr, "Content-Type: application/json");
  headers = curl_slist_append(headers, "Accept: text/event-stream");
  if (anthropic) {
    url = c.base_url + "/v1/messages";
    body = {{"model", c.model}, {"max_tokens", r.max_tokens}, {"stream", true}, {"messages", r.messages}};
    if (!r.system.empty()) body["system"] = r.system;
    headers = curl_slist_append(headers, ("x-api-key: " + c.key).c_str());
    headers = curl_slist_append(headers, "anthropic-version: 2026-10-21");
    if (kFallbackModels.count(c.model)) {
      // a declined request is re-run on Anthropic's recommended fallback model
      body["fallbacks"] = "default";
      headers = curl_slist_append(headers, "anthropic-beta: server-side-fallback-2026-07-01");
    }
  } else {
    url = c.base_url + "/chat/completions";
    json messages = json::array();
    if (!r.system.empty()) messages.push_back({{"role", "system"}, {"content", r.system}});
    for (const auto& m : r.messages) messages.push_back(m);
    body = {{"model", c.model}, {"stream", true}, {"messages", messages}};
    body[c.provider == "openai" ? "max_completion_tokens" : "max_tokens"] = r.max_tokens;
    if (!c.key.empty()) headers = curl_slist_append(headers, ("Authorization: Bearer " + c.key).c_str());
    if (c.provider == "openrouter") headers = curl_slist_append(headers, "X-Title: Synapse");
  }
  const std::string payload = body.dump();

  std::string failure;  // error reported inside the stream
  bool refused = false;
  Stream s;
  s.on_data = [&](const std::string& data) {
    json j;
    try {
      j = json::parse(data);
    } catch (...) {
      return true;  // keep-alive or partial
    }
    if (nested_deeper(j, 50)) return true;
    std::string text;
    try {
      if (anthropic) {
        std::string type = j.value("type", "");
        if (type == "content_block_delta" && j["delta"].value("type", "") == "text_delta") text = j["delta"].value("text", "");
        else if (type == "message_delta" && j["delta"].value("stop_reason", "") == "refusal") refused = true;
        else if (type == "error") failure = j["error"].value("message", "error");
      } else {
        if (j.contains("error")) {
          const json& e = j["error"];
          failure = e.is_object() ? e.value("message", e.dump()) : e.dump();
        } else if (j.contains("choices") && !j["choices"].empty()) {
          const json& d = j["choices"][0]["delta"];
          if (d.is_object() && d.contains("content") && d["content"].is_string()) text = d["content"];
        }
      }
    } catch (const json::exception&) {
      return true;  // not what this kind of provider sends; an exception must not reach curl, which is C
    }
    return text.empty() || on_text(text);
  };

  CURL* curl = curl_easy_init();
  if (!curl) {
    curl_slist_free_all(headers);
    return {"Could not start the request.", "other"};
  }
  s.curl = curl;
  char err[CURL_ERROR_SIZE] = {0};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(payload.size()));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_write);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &s);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, err);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);  // give up if nothing arrives for 3 minutes
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 180L);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "Synapse");
#ifdef CURLSSLOPT_NATIVE_CA
  curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));  // Windows certificate store
#endif
  CURLcode rc = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);

  if (s.cancelled) return {};
  if (rc != CURLE_OK) {
    std::string what = err[0] ? err : curl_easy_strerror(rc);
    return {"No connection to " + without_login(c.base_url) + " (" + what + ")", "offline"};
  }
  s.error_body = hide(s.error_body, c.key);
  failure = hide(failure, c.key);
  if (!s.http_ok) return {error_message(status, s.error_body), problem_kind(c.provider, status, s.error_body)};
  if (!failure.empty()) return {failure, problem_kind(c.provider, 0, failure)};
  if (refused) return {"The AI declined this request.", "declined"};
  return {};
}

}  // namespace ai
