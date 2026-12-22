#pragma once

#include <functional>
#include <json.hpp>
#include <string>

// Optional AI with the user's own key. The browser never sees the key: it
// sends the prompt to /api/ai/chat and the backend forwards it to the
// provider, streaming the answer back.
//
//   anthropic  Messages API (/v1/messages)
//   all others OpenAI-compatible /chat/completions (OpenAI, Gemini, OpenRouter,
//              Mistral, Ollama, LM Studio, …)
namespace ai {

struct Config {
  std::string provider;
  std::string base_url;  // empty = provider default
  std::string model;     // empty = provider default
  std::string key;       // plain text, only in memory
};

// Provider defaults filled in; empty provider if unknown.
Config resolved(Config c);
// Scheme, name and port the key would be sent to.
std::string server_of(const Config& c);
// The address without "name:password@".
std::string without_login(const std::string& url);
bool needs_key(const std::string& provider);

struct Request {
  std::string system;
  nlohmann::json messages;  // [{role: user|assistant, content: string}]
  int max_tokens = 4096;
};

// What went wrong. `kind` lets the app say it in plain words and offer a way out:
//   credit  nothing left on the account       limit  too many requests for now
//   key     missing, wrong or not allowed     model  the provider does not have it
//   busy    the provider has a problem        long   more text than the model takes
//   offline no connection                     declined | other
struct Problem {
  std::string message;  // empty = everything went well
  std::string kind;
};

// Kind for an error answer (status 0: reported inside of the stream).
std::string problem_kind(const std::string& provider, long status, const std::string& message);

// Streams the answer: on_text gets each new piece and returns false to stop.
Problem chat(const Config& c, const Request& r, const std::function<bool(const std::string&)>& on_text);

}  // namespace ai
