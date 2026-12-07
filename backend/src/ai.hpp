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
bool needs_key(const std::string& provider);

struct Request {
  std::string system;
  nlohmann::json messages;  // [{role: user|assistant, content: string}]
  int max_tokens = 4096;
};

// Streams the answer: on_text gets each new piece and returns false to stop.
// Returns "" on success, otherwise a message for the user.
std::string chat(const Config& c, const Request& r, const std::function<bool(const std::string&)>& on_text);

}  // namespace ai
