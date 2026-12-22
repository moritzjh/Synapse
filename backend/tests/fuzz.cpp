// Fuzzing of everything that reads untrusted text: Markdown files, note content, MCP messages,
// the tokenizer, messages of device sync. Build with clang and -DSYNAPSE_FUZZ=ON (AddressSanitizer + UBSan), then e.g.
//
//   FUZZ_TARGET=markdown ./synapse_fuzz -max_total_time=60 corpus/
//
// Targets: markdown, content, mcp, sync, tokenizer. Found inputs become checks in tests.cpp.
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
#include "sync_canvas.hpp"
#include "sync_apply.hpp"
#include "sync_merge.hpp"
#include "sync_net.hpp"
#include "sync_noise.hpp"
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

// The handshake and the frames of a connection, before anybody has shown who they are.
void fuzz_frames(const std::string& text) {
  static const noise::KeyPair own = noise::new_key_pair(), other = noise::new_key_pair();
  using H = noise::Handshake;
  try {
    H xx(H::XX, false, "p", own);
    xx.read(text.substr(0, 32));
    xx.write();
    xx.read(text.size() > 32 ? text.substr(32) : "");
    fail("somebody without a key got through");
  } catch (const noise::Error&) {
  }
  try {
    H(H::IK, false, "p", own).read(text);
    fail("somebody without a key got through");
  } catch (const noise::Error&) {
  }
  // the same bytes as answers to a device that calls
  try {
    H ik(H::IK, true, "p", own, other.open);
    ik.write();
    ik.read(text);
    fail("somebody without a key got through");
  } catch (const noise::Error&) {
  }
  H a(H::XX, true, "p", own), b(H::XX, false, "p", other);
  b.read(a.write()), a.read(b.write()), b.read(a.write());
  auto in = b.receiver();
  try {
    noise::open_long(in, text, 1 << 20);
    fail("a message without a key got through");
  } catch (const noise::Error&) {
  }
}

// What a connected device says once it is decrypted: questions to the side that is called, and answers to the
// side that calls. Whatever is accepted has to be readable for everything else.
void fuzz_sync(const std::string& text) {
  struct SyncApp : App {
    SyncStore sync{store, std::string(32, 'd')};
    SyncApply apply{service, sync};
    SyncApp() { sync.set_link(std::string(32, 'e'), {std::string(32, 'f'), "", 0, 0, 0, 1, 0}); }
  };
  static std::unique_ptr<SyncApp> app;
  static int runs = 0;
  if (!app || ++runs % 2000 == 0) {
    app.reset();
    app = std::make_unique<SyncApp>();
  }
  fuzz_frames(text);
  try {
    net::clean_url(text);
  } catch (const std::invalid_argument&) {
  }
  if (is_file_name(text) && fs::path(text).filename().string() != text) fail("not a plain file name");

  const json msg = json::parse(text, nullptr, false);
  if (msg.is_discarded() || nested_deeper(msg, 20)) return;
  if (msg.is_object() && msg.contains("boards") && msg["boards"].is_array() && msg["boards"].size() == 3) {
    const json& c = msg["boards"];
    if (const auto m = sync_canvas::merge(c[0].dump(), c[1].dump(), c[2].dump(), true)) {
      if (CanvasFiles::parsed(m->text).is_discarded()) fail("a merged canvas is not a canvas");
      sync_canvas::files(m->text);
      sync_canvas::rename_files(m->text, [](const std::string& n) { return n + "x"; });
    }
  }
  const std::string peer(32, 'e');
  try {
    if (!msg.is_object()) return;
    if (msg.contains("op")) return void(app->apply.answer(peer, msg).dump(-1, ' ', false, json::error_handler_t::replace));
    if (msg.contains("make")) return app->apply.take_folders(msg);
    if (msg.contains("base")) {
      const auto part = [&](const char* k) { return parse_content(msg.contains(k) && msg[k].is_string() ? msg[k].get<std::string>() : msg.value(k, json()).dump()); };
      if (const auto m = merge::documents(part("base"), part("ours"), part("theirs"), true); m && !nested_deeper(m->doc, 100)) {
        bool usable = true;
        for (const char* k : {"base", "ours", "theirs"}) try { check_doc(part(k)); } catch (const std::exception&) { usable = false; }
        if (usable) check_doc(m->doc), use_doc(m->doc);
      }
      return;
    }
    SyncApply::Partner p;
    p.id = peer, p.name = "Fuzz";
    p.ask = [&](const json&) { return msg; };
    app->apply.take(p, msg);
    const std::string key = msg.value("key", "");
    if (key.rfind("note:", 0) == 0)
      if (const json v = app->sync.read(key).value; v.is_object()) use_doc(parse_content(v["content"]));
  } catch (const std::exception&) {
    // the round stops with an error
  } catch (const SyncApply::TooManyDeleted&) {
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
  else if (target == "sync") fuzz_sync(text);
  else if (target == "tokenizer") fuzz_tokenizer(text);
  else fail("unknown FUZZ_TARGET");
  return 0;
}
