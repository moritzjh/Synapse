// Fuzzing of everything that reads untrusted text: Markdown files, note content, MCP messages,
// the tokenizer. Build with clang and -DSYNAPSE_FUZZ=ON (AddressSanitizer + UBSan), then e.g.
//
//   FUZZ_TARGET=markdown ./synapse_fuzz -max_total_time=60 corpus/
//
// Targets: markdown, content, mcp, tokenizer. Found inputs become checks in tests.cpp.
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#include "content.hpp"
#include "explain.hpp"
#include "markdown.hpp"
#include "mcp.hpp"
#include "note_store.hpp"
#include "note_templates.hpp"
#include "passages.hpp"
#include "semantic_index.hpp"
#include "service.hpp"
#include "tokenizer.hpp"
#include "vault.hpp"
#include "wikilinks.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

[[noreturn]] void fail(const std::string& what) {
  std::cerr << "FUZZ: " << what << std::endl;
  std::abort();
}

// Whatever was accepted as a document must get through everything that reads documents later.
void use_doc(const json& doc) {
  doc_to_markdown(doc);
  extract_wikilinks(plain_text(doc));
  extract_cards(doc);
  for (const auto& p : split_note(doc)) split_page(p.text, 1);
  linked_pdfs(doc);
  fill_template_doc(doc, {"{{title}}", {2026, 2, 28}, 9, 5, true});
  try {
    explain_passages(doc);
  } catch (const json::exception&) {
    // explain mode answers with an error, nothing else depends on it
  }
}

void fuzz_markdown(const std::string& text) {
  if (!json::accept(json(text).dump(-1, ' ', false, json::error_handler_t::ignore))) return;
  try {
    (void)json(text).dump();
  } catch (const json::exception&) {
    return;  // not UTF-8: the vault and the API never let this through
  }
  json doc;
  try {
    for (const auto& term : query_terms(text)) term_stem(term);
    fill_template(text, {"x", {2026, 12, 31}, 23, 59, false});
    doc = markdown_to_doc(text);
    if (nested_deeper(doc, 100)) fail("nested too deeply");
    doc = json::parse(doc.dump());
    use_doc(doc);
    use_doc(markdown_to_doc(doc_to_markdown(doc)));
  } catch (const std::exception& e) {
    fail(e.what());
  }
}

void fuzz_content(const std::string& text) {
  json doc;
  try {
    doc = parse_content(text);
    if (nested_deeper(doc, 100)) return;
    check_doc(doc);
  } catch (const std::exception&) {
    return;  // refused with an error message
  }
  try {
    use_doc(doc);
    use_doc(markdown_to_doc(doc_to_markdown(doc)));
  } catch (const json::type_error& e) {
    if (e.id == 316) return;  // invalid UTF-8 inside plain text
    fail(e.what());
  } catch (const std::exception& e) {
    fail(e.what());
  }
}

struct App {
  fs::path dir = fs::temp_directory_path() / ("synapse-fuzz-" + std::to_string(std::rand()));
  NoteStore store{":memory:"};
  SemanticIndex semantic{store, nullptr};
  Vault vault{store, dir, [](int64_t) {}, [](int64_t) {}};
  Service service{store, semantic, vault};
  McpServer mcp{service};
  App() { service.create_note("One", "Question >> Answer\n[[Two]]", ""); }
  ~App() { fs::remove_all(dir); }
};

void fuzz_mcp(const std::string& text) {
  static std::unique_ptr<App> app;
  static int runs = 0;
  if (!app || ++runs % 2000 == 0) {
    app.reset();
    app = std::make_unique<App>();
  }
  json msg = json::parse(text, nullptr, false);
  if (msg.is_discarded() || nested_deeper(msg, 200)) return;
  // a bare tool call saves the fuzzer from finding the envelope: {"name": …, "arguments": …}
  if (msg.is_object() && msg.contains("name")) msg = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", msg}};
  try {
    if (auto r = app->mcp.handle(msg)) (void)r->dump(-1, ' ', false, json::error_handler_t::replace);
  } catch (const std::exception&) {
    // the server answers these with an error
  }
}

void fuzz_tokenizer(const std::string& text) {
  static const Tokenizer tok = [] {
    const char* f = std::getenv("FUZZ_TOKENIZER");
    if (!f) fail("set FUZZ_TOKENIZER to a tokenizer.json");
    return Tokenizer(f);
  }();
  if (tok.encode(text, 64).size() > 64) fail("too many tokens");
  tok.encode_windows(text, 64, 4);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static const std::string target = std::getenv("FUZZ_TARGET") ? std::getenv("FUZZ_TARGET") : "markdown";
  const std::string text(reinterpret_cast<const char*>(data), size);
  if (target == "markdown") fuzz_markdown(text);
  else if (target == "content") fuzz_content(text);
  else if (target == "mcp") fuzz_mcp(text);
  else if (target == "tokenizer") fuzz_tokenizer(text);
  else fail("unknown FUZZ_TARGET");
  return 0;
}
