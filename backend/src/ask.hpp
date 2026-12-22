#pragma once

#include <json.hpp>
#include <memory>
#include <mutex>
#include <string>

#include "mcp.hpp"
#include "note_store.hpp"
#include "passage_index.hpp"
#include "scans.hpp"
#include "semantic_index.hpp"

// "Ask your notes and PDFs": the JSON side of the passage search, and the saved conversations.
// The answer itself is written by the user's AI provider through /api/ai/chat, from passages
// the page got here. Everything in a request is checked; errors are ServiceError.
class Ask {
 public:
  Ask(NoteStore& store, PassageIndex& passages, SemanticIndex& semantic, const std::string& chats_db, Scans* scans = nullptr);

  // {question, context?, scope?: {folders?: [..], notes?: [id], pdfs?: [name]}, limit?, mode?}
  // → {passages: [{kind, note_id | pdf, title, folder, heading, page, anchor, text}], semantic, pending}
  nlohmann::json search(const nlohmann::json& body);
  // The PDFs of the vault and how far the index is.
  nlohmann::json sources();
  // {name, version, title, pages: ["text of page 1", …]}; no pages = it could not be opened
  nlohmann::json set_pdf_text(const nlohmann::json& body);

  nlohmann::json chats();
  nlohmann::json chat(int64_t id);
  // {title, scope, messages}. id 0 = new.
  nlohmann::json save_chat(int64_t id, const nlohmann::json& body);
  void delete_chat(int64_t id);

  void add_tools(McpServer& mcp);

  // Only the fields a scope may have; null = everything.
  static nlohmann::json clean_scope(const nlohmann::json& scope);
  std::optional<PassageIndex::Scope> resolve(const nlohmann::json& scope);

 private:

  NoteStore& store_;
  PassageIndex& passages_;
  SemanticIndex& semantic_;
  Scans* scans_;
  std::mutex mu_;
  std::unique_ptr<Db> db_;  // conversations: the user's own, unlike the index kept apart from it
};
