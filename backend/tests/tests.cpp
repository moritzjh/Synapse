// Small self-contained test runner (no external framework).
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>

#include <httplib.h>

#include "access.hpp"
#include "content.hpp"
#include "server.hpp"
#include "explain.hpp"
#include "fsrs.hpp"
#include "markdown.hpp"
#include "mock_exam.hpp"
#include "note_templates.hpp"
#include "service.hpp"
#include "sha256.hpp"
#include "secrets.hpp"
#include "wikilinks.hpp"

namespace {
int failures = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK(" #cond ") failed\n"; \
      ++failures;                                                            \
    }                                                                        \
  } while (0)

using json = nlohmann::json;

json para(const std::string& t) { return {{"type", "paragraph"}, {"content", {{{"type", "text"}, {"text", t}}}}}; }
json item(json content) { return {{"type", "listItem"}, {"content", content}}; }
json bullets(json items) { return {{"type", "bulletList"}, {"content", items}}; }
json doc(json blocks) { return {{"type", "doc"}, {"content", blocks}}; }

void test_wikilinks() {
  auto l = extract_wikilinks("a [[One]] b [[Two|alias]] [[Three#h]] [[One]] [[\nno]]");
  CHECK(l.size() == 3);
  CHECK(l[0] == "One" && l[1] == "Two" && l[2] == "Three");
}

void test_plain_text() {
  CHECK(plain_text(parse_content("hello\nworld")) == "hello\nworld");
  json d = doc({para("Titel"), bullets({item({para("eins")}), item({para("zwei")})})});
  CHECK(plain_text(d) == "Titel\neins\nzwei");
}

void test_cards() {
  json d = doc({
      para("Hauptstadt von Frankreich >> Paris"),
      para("ATP :: Adenosintriphosphat"),
      para("Die {{Mitochondrien}} sind die {{Kraftwerke}} der Zelle"),
      para("Organellen der Zelle >>"),
      bullets({item({para("Zellkern")}), item({para("Ribosomen")}), item({para("Golgi-Apparat")})}),
      para("std::vector and x>>2 are not cards"),
      {{"type", "codeBlock"}, {"content", {{{"type", "text"}, {"text", "a >> b"}}}}},
  });
  auto cards = extract_cards(d);
  CHECK(cards.size() == 5);
  if (cards.size() != 5) return;
  CHECK(cards[0].kind == "basic" && cards[0].front == "Hauptstadt von Frankreich" && cards[0].data["back"] == "Paris");
  CHECK(cards[1].kind == "basic" && cards[1].front == "ATP");
  CHECK(cards[2].kind == "reverse" && cards[2].front == "Adenosintriphosphat" && cards[2].data["back"] == "ATP");
  CHECK(cards[3].kind == "cloze" && cards[3].data["segments"].size() == 5);
  CHECK(cards[3].data["segments"][1]["cloze"] == "Mitochondrien");
  CHECK(cards[4].kind == "list" && cards[4].data["items"].size() == 3);

  // Nested list inside a list item: "Frage >>" with children.
  json nested = doc({bullets({item({para("Phasen der Mitose >>"),
                                    bullets({item({para("Prophase")}), item({para("Metaphase")})})})})});
  auto c2 = extract_cards(parse_content(nested.dump()));
  CHECK(c2.size() == 1 && c2[0].kind == "list" && c2[0].data["items"][1] == "Metaphase");

  // Plain-text notes support the same syntax.
  auto c3 = extract_cards(parse_content("Frage >>\n- a\n- b\nX :: Y"));
  CHECK(c3.size() == 3 && c3[0].kind == "list");
}

void test_fsrs() {
  const int64_t day = 86'400'000;
  fsrs::CardState c;
  int64_t t = 1'000'000'000'000;
  c = fsrs::review(c, fsrs::Good, t);
  CHECK(c.state == fsrs::State::Learning && c.due - t == 10 * 60'000);
  c = fsrs::review(c, fsrs::Good, t + 10 * 60'000);
  CHECK(c.state == fsrs::State::Review && c.due - (t + 10 * 60'000) >= day);
  int64_t first_ivl = c.due - c.last_review;
  auto good = fsrs::review(c, fsrs::Good, c.due);
  auto hard = fsrs::review(c, fsrs::Hard, c.due);
  auto easy = fsrs::review(c, fsrs::Easy, c.due);
  auto again = fsrs::review(c, fsrs::Again, c.due);
  CHECK(good.due - c.due > first_ivl);
  CHECK(hard.due < good.due && good.due < easy.due);
  CHECK(again.state == fsrs::State::Relearning && again.lapses == 1 && again.stability < c.stability);
  CHECK(std::abs(fsrs::retrievability(c, c.last_review + static_cast<int64_t>(c.stability * day)) - 0.9) < 1e-6);
}

void test_markdown_export() {
  json d = json::parse(R"({"type": "doc", "content": [
    {"type": "heading", "attrs": {"level": 2}, "content": [{"type": "text", "text": "Titel"}]},
    {"type": "paragraph", "content": [
      {"type": "text", "text": "Ein "},
      {"type": "text", "text": "fett", "marks": [{"type": "bold"}]},
      {"type": "text", "text": " und kursiv", "marks": [{"type": "bold"}, {"type": "italic"}]},
      {"type": "text", "text": " 2*3 snake_case [[Link]] {{Lücke}} >> x"}]},
    {"type": "bulletList", "content": [
      {"type": "listItem", "content": [
        {"type": "paragraph", "content": [{"type": "text", "text": "eins"}]},
        {"type": "bulletList", "content": [{"type": "listItem", "content": [
          {"type": "paragraph", "content": [{"type": "text", "text": "tief"}]}]}]}]},
      {"type": "listItem", "content": [{"type": "paragraph", "content": [{"type": "text", "text": "zwei"}]}]}]},
    {"type": "taskList", "content": [{"type": "taskItem", "attrs": {"checked": true}, "content": [
      {"type": "paragraph", "content": [{"type": "text", "text": "fertig"}]}]}]},
    {"type": "codeBlock", "attrs": {"language": "cpp"}, "content": [{"type": "text", "text": "int x = 1;"}]},
    {"type": "mermaid", "attrs": {"code": "graph LR\n  A-->B"}},
    {"type": "image", "attrs": {"src": "/uploads/abc.png", "alt": "Bild"}},
    {"type": "table", "content": [
      {"type": "tableRow", "content": [
        {"type": "tableHeader", "content": [{"type": "paragraph", "content": [{"type": "text", "text": "A"}]}]},
        {"type": "tableHeader", "content": [{"type": "paragraph", "content": [{"type": "text", "text": "B|C"}]}]}]},
      {"type": "tableRow", "content": [
        {"type": "tableCell", "content": [{"type": "paragraph", "content": [{"type": "text", "text": "1"}]}]},
        {"type": "tableCell", "content": [{"type": "paragraph", "content": [{"type": "text", "text": "2"}]}]}]}]}
  ]})");
  std::string md = doc_to_markdown(d);
  const std::string expected =
      "## Titel\n\n"
      "Ein **fett *und kursiv*** 2\\*3 snake_case [[Link]] {{Lücke}} >> x\n\n"
      "- eins\n  - tief\n- zwei\n\n"
      "* [x] fertig\n\n"
      "```cpp\nint x = 1;\n```\n\n"
      "```mermaid\ngraph LR\n  A-->B\n```\n\n"
      "![Bild](attachments/abc.png)\n\n"
      "| A | B\\|C |\n| --- | --- |\n| 1 | 2 |\n";
  CHECK(md == expected);
  if (md != expected) std::cerr << "---- got ----\n" << md << "-------------\n";

  // Markdown → doc → Markdown is stable.
  json back = markdown_to_doc(md);
  std::string md2 = doc_to_markdown(back);
  CHECK(md2 == md);
  if (md2 != md) std::cerr << "---- roundtrip ----\n" << md2 << "-------------\n";
  CHECK(back["content"][6]["type"] == "image" && back["content"][6]["attrs"]["src"] == "/uploads/abc.png");
  CHECK(back["content"][5]["type"] == "mermaid");
  // Cards and text survive the trip.
  CHECK(extract_cards(back).size() == extract_cards(d).size());
}

void test_markdown_import() {
  json d = markdown_to_doc("Text mit ==Markierung== und <u>unter</u>.\nZweite Zeile\n\n1. a\n2. b\n\n> Zitat\n");
  CHECK(d["content"].size() == 3);
  auto p = d["content"][0]["content"];
  CHECK(p[1]["marks"][0]["type"] == "highlight" && p[1]["text"] == "Markierung");
  CHECK(p[3]["marks"][0]["type"] == "underline");
  CHECK(p[5]["type"] == "hardBreak");
  CHECK(d["content"][1]["type"] == "orderedList" && d["content"][1]["content"][1]["content"][0]["type"] == "paragraph");
  CHECK(d["content"][2]["type"] == "blockquote");
  // Frage >> + list remains a list card after import.
  auto cards = extract_cards(markdown_to_doc("Organellen >>\n- Kern\n- Ribosom\n"));
  CHECK(cards.size() == 1 && cards[0].kind == "list");
}

void test_markdown_blocks() {
  json d = json::parse(R"({"type": "doc", "content": [
    {"type": "callout", "attrs": {"kind": "tip"}, "content": [{"type": "paragraph", "content": [{"type": "text", "text": "Merke dir das"}]}]},
    {"type": "details", "content": [
      {"type": "detailsSummary", "content": [{"type": "text", "text": "Mehr zeigen"}]},
      {"type": "detailsContent", "content": [{"type": "paragraph", "content": [{"type": "text", "text": "Versteckt"}]}]}]},
    {"type": "pageLink", "attrs": {"noteId": 7, "title": "Mitose"}},
    {"type": "image", "attrs": {"src": "/uploads/zelle.png", "alt": "Zelle",
      "occlusions": [{"id": "a", "x": 0.1, "y": 0.2, "w": 0.3, "h": 0.1, "label": "Kern"}]}},
    {"type": "database", "attrs": {"id": "db1", "title": "Aufgaben",
      "properties": [{"id": "t", "name": "Aufgabe", "type": "title"},
                     {"id": "s", "name": "Status", "type": "status", "options": [{"id": "o1", "name": "Erledigt"}]},
                     {"id": "f", "name": "Formel", "type": "formula", "formula": "1 --> 2"}],
      "rows": [{"id": "r1", "cells": {"t": "Mitose lernen | wichtig", "s": "o1"}}]}}
  ]})");
  std::string md = doc_to_markdown(d);
  CHECK(md.find("> [!tip]\n> Merke dir das\n") != std::string::npos);
  CHECK(md.find("> [!toggle]- Mehr zeigen\n> Versteckt\n") != std::string::npos);
  CHECK(md.find("[[Mitose]]") != std::string::npos);
  CHECK(md.find("<!-- synapse-occlusion [") != std::string::npos);
  CHECK(md.find("| Mitose lernen \\| wichtig | Erledigt |   |") != std::string::npos);
  CHECK(md.find("1 --> 2") == std::string::npos);  // "-->" must not end the comment early

  json back = markdown_to_doc(md);
  const auto& c = back["content"];
  CHECK(c.size() == 5);
  if (c.size() != 5) {
    std::cerr << md << "\n" << back.dump(2) << "\n";
    return;
  }
  CHECK(c[0]["type"] == "callout" && c[0]["attrs"]["kind"] == "tip");
  CHECK(c[1]["type"] == "details" && c[1]["content"][1]["content"][0]["content"][0]["text"] == "Versteckt");
  CHECK(c[3]["type"] == "image" && c[3]["attrs"]["occlusions"][0]["label"] == "Kern");
  CHECK(c[4]["type"] == "database" && c[4]["attrs"]["properties"][2]["formula"] == "1 --> 2");
  CHECK(doc_to_markdown(back) == md);

  auto cards = extract_cards(back);
  CHECK(cards.size() == 1 && cards[0].kind == "occlusion" && cards[0].data["masks"].size() == 1);
  std::string text = plain_text(back);
  CHECK(text.find("Aufgaben") != std::string::npos && text.find("Erledigt") != std::string::npos);
  CHECK(text.find("[[Mitose]]") != std::string::npos);
}

void test_exam_scheduling() {
  const int64_t day = 86'400'000;
  int64_t t = 1'000'000'000'000;
  fsrs::CardState c;
  c = fsrs::review(c, fsrs::Good, t);
  c = fsrs::review(c, fsrs::Good, t + 600'000);  // graduated
  // Without an exam the next good review is far away.
  auto free = fsrs::review(c, fsrs::Good, c.due);
  int64_t exam = c.due + 12 * day;
  auto exam_card = fsrs::review(c, fsrs::Good, c.due, {}, exam);
  CHECK(free.due > exam);
  CHECK(exam_card.due < exam && exam_card.due >= exam - 2 * day);
  // A card that will clearly be remembered on exam day is not pulled forward.
  fsrs::CardState strong = c;
  strong.stability = 400;
  auto s2 = fsrs::review(strong, fsrs::Good, c.due, {}, exam);
  CHECK(s2.due > exam);
}
void test_markdown_math() {
  std::string md = "Energie $E = mc^2$ >> Einstein\n\n$$\n\\int_0^1 x\\,dx = \\frac{1}{2}\n$$\n\nKostet 5 \\$ und 10 \\$\n";
  json d = markdown_to_doc(md);
  const auto& c = d["content"];
  CHECK(c.size() == 3);
  if (c.size() != 3) {
    std::cerr << d.dump(2) << "\n";
    return;
  }
  CHECK(c[0]["content"][1]["type"] == "inlineMath" && c[0]["content"][1]["attrs"]["latex"] == "E = mc^2");
  CHECK(c[1]["type"] == "blockMath" && c[1]["attrs"]["latex"] == "\\int_0^1 x\\,dx = \\frac{1}{2}");
  CHECK(c[2]["content"][0]["text"] == "Kostet 5 $ und 10 $");
  CHECK(doc_to_markdown(d) == md);
  if (doc_to_markdown(d) != md) std::cerr << doc_to_markdown(d);
  auto cards = extract_cards(d);
  CHECK(cards.size() == 1 && cards[0].front == "Energie $E = mc^2$" && cards[0].data["back"] == "Einstein");
}

void test_explain() {
  json d = markdown_to_doc(
      "# Zelle\n\nDie Mitochondrien sind das Kraftwerk der Zelle und erzeugen ATP.\n\n"
      "Phasen der Mitose >>\n- Prophase\n- Metaphase\n- Anaphase\n\n"
      "Energie >> $E = mc^2$\n\n```\ncode wird ignoriert\n```\n");
  auto ps = explain_passages(d);
  CHECK(ps.size() == 3);
  if (ps.size() != 3) return;
  CHECK(ps[0].heading == "Zelle" && ps[0].text.find(">>") == std::string::npos);
  CHECK(ps[1].text == "Phasen der Mitose: Prophase; Metaphase; Anaphase");  // question + its answer list
  CHECK(ps[2].text == "Energie – $E = mc^2$");

  // without a model the key terms decide
  auto r = explain_compare(d, "Mitochondrien erzeugen ATP, sie sind das Kraftwerk jeder Zelle.", nullptr, 0.5);
  CHECK(!r.semantic && r.passages[0].status == "covered" && r.passages[1].status == "missing");
  CHECK(!r.passages[1].missing_terms.empty() && r.passages[1].missing_terms[0] == "Phasen");
  CHECK(r.score > 0.2 && r.score < 0.7);
  CHECK(explain_compare(d, "", nullptr, 0.5).score == 0);

  // with embeddings: a paraphrase without the same words still counts as partly covered
  EmbedFn fake = [](const std::vector<std::string>& texts) {
    std::vector<std::vector<float>> out;
    for (const auto& t : texts) out.push_back(t.find("Teilung") != std::string::npos || t.find("Mitose") != std::string::npos ? std::vector<float>{1, 0} : std::vector<float>{0, 1});
    return out;
  };
  auto r2 = explain_compare(d, "Bei der Teilung trennen sich die Chromosomen.", fake, 0.5);
  CHECK(r2.semantic && r2.passages[1].status == "partial" && r2.passages[0].status == "missing");
}

// Review scopes (folder / note), folder colours and untitled notes, on a real store + vault.
void test_vault_scopes() {
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / ("synapse-test-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);

    svc.create_folder("Uni/Bio");
    svc.create_folder("Unikram");
    svc.create_folder("O'Brien");
    int64_t zelle = svc.create_note_markdown("Zelle", "Kern >> Steuerzentrale", "Uni/Bio")["id"];
    int64_t mitose = svc.create_subpage(zelle, "Mitose", "")["id"];
    svc.update_note_markdown(mitose, "Mitose", "Phasen >>\n- Pro\n- Meta\n");
    svc.create_note_markdown("Andere", "A >> B", "Unikram");
    svc.create_note_markdown("Zitat", "C >> D", "O'Brien");

    auto total = [&](const std::string& path) { return svc.review_stats({0, path})["total"].get<int>(); };
    CHECK(total("") == 4);
    CHECK(total("Uni") == 2);            // Zelle + its subpage, not "Unikram"
    CHECK(total("Uni/Bio/Zelle.md") == 2);
    CHECK(total("Uni/Bio/Zelle/Mitose.md") == 1);
    CHECK(total("Unikram") == 1);
    CHECK(total("O'Brien") == 1);        // quoted safely
    // a scoped session introduces all of its new cards, regardless of the daily limit
    CHECK(svc.review_queue({0, "Uni"}).size() == 2);

    svc.set_folder_meta("Uni/Bio", "green", "🧬");
    svc.rename_folder("Uni", "Studium");
    json meta = svc.tree()["folder_meta"];
    CHECK(meta.contains("Studium/Bio") && meta["Studium/Bio"]["icon"] == "🧬" && !meta.contains("Uni/Bio"));
    CHECK(total("Studium/Bio") == 2);
    svc.set_folder_meta("Studium/Bio", "", "");
    CHECK(svc.tree()["folder_meta"].empty());

    // A note without a title lives in "Ohne Titel.md" but keeps its empty title,
    // also after the file was edited in another app.
    int64_t untitled = svc.create_note("", "")["id"];
    CHECK(fs::exists(dir / "vault" / "Ohne Titel.md"));
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));  // mtime granularity
    std::ofstream(dir / "vault" / "Ohne Titel.md", std::ios::app) << "Neuer Text\n";
    vault.start();
    CHECK(store.get(untitled)->title.empty());
    CHECK(svc.note_markdown(untitled).find("Neuer Text") != std::string::npos);
  }
  fs::remove_all(dir);
}
}  // namespace

static void test_sha256() {
  CHECK(Sha256::of("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(Sha256::of("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(Sha256::of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  std::string million(1000000, 'a');
  CHECK(Sha256::of(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

static std::string hex(std::string_view s) {
  static const char* d = "0123456789abcdef";
  std::string o;
  for (unsigned char c : s) o += {d[c >> 4], d[c & 15]};
  return o;
}

static void test_secrets() {
  namespace fs = std::filesystem;
  using namespace secrets;
  auto mac = hmac_sha256("Jefe", "what do ya want for nothing?");  // RFC 4231 case 2
  CHECK(hex(std::string_view(reinterpret_cast<const char*>(mac.data()), 32)) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
  std::string key;
  for (int i = 0; i < 32; i++) key += static_cast<char>(i);
  std::string nonce("\0\0\0\0\0\0\0\x4a\0\0\0\0", 12);  // RFC 8439 2.4.2
  std::string ct = chacha20(key, nonce, 1, "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.");
  CHECK(hex(ct.substr(0, 16)) == "6e2e359a2568f98041ba0728dd0d6981");
  CHECK(hex(ct.substr(ct.size() - 2)) == "874d");
  CHECK(base64_decode(base64_encode("ab")) == "ab" && base64_encode("abc") == "YWJj" && base64_encode("a") == "YQ==");

  fs::path dir = fs::temp_directory_path() / ("synapse-secrets-" + std::to_string(::getpid()));
  fs::remove_all(dir);
  std::string sealed = seal("sk-test-1234", dir);
  CHECK(is_sealed(sealed) && sealed.find("sk-test") == std::string::npos);
  CHECK(open(sealed, dir) == "sk-test-1234");
  CHECK(seal("sk-test-1234", dir) != sealed);  // fresh nonce every time
  std::string bad = sealed;
  bad[bad.size() - 5] = bad[bad.size() - 5] == 'A' ? 'B' : 'A';
  bool threw = false;
  try {
    open(bad, dir);
  } catch (const std::exception&) {
    threw = true;
  }
  CHECK(threw);
  CHECK((fs::status(dir / "secret.key").permissions() & fs::perms::group_all) == fs::perms::none);
  fs::remove_all(dir);
}

// Who gets in: the computer itself, paired devices, a server with a password.
static void test_access() {
  namespace fs = std::filesystem;
  using nlohmann::json;
  const fs::path dir = fs::temp_directory_path() / ("synapse-access-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "public" / "assets");
  std::ofstream(dir / "public" / "index.html") << "<html>";
  std::ofstream(dir / "outside.png") << "secret";
  fs::create_directories(dir / "desktop" / "vault" / "attachments");
  std::ofstream(dir / "desktop" / "vault" / "attachments" / "x.png") << "secret";
  auto options = [&](const char* name) {
    ServerOptions o;
    o.port = 0;
    o.lan_port = 0;
    o.default_vault = dir / name / "vault";
    o.settings_file = dir / name / "settings.json";
    o.static_dir = (dir / "public").string();
    return o;
  };
  const char* J = "application/json";
  auto cookie = [](const httplib::Result& r) {
    std::string c = r->get_header_value("Set-Cookie");
    CHECK(c.find("HttpOnly") != std::string::npos && c.find("SameSite=Strict") != std::string::npos);
    return httplib::Headers{{"Cookie", c.substr(0, c.find(';'))}};
  };
  {
    ServerOptions o = options("desktop");
    o.desktop = true;
    SynapseServer server(o);
    std::thread t([&] { server.run(); });
    httplib::Client pc("127.0.0.1", server.wait_until_ready());
    CHECK(pc.Get("/api/notes")->status == 200);  // the computer itself needs no login
    CHECK(pc.Get("/api/notes", {{"Host", "evil.example"}})->status == 403);
    CHECK(pc.Post("/api/access/pair", "{}", J)->status == 409);  // off by default
    CHECK(pc.Put("/api/access", R"({"password":"long enough"})", J)->status == 409);
    auto on = json::parse(pc.Put("/api/access", R"({"lan":true})", J)->body);
    const int port = on["lan"]["port"];
    CHECK(port > 0);

    httplib::Client phone("127.0.0.1", port);
    phone.set_keep_alive(true);
    for (const char* p : {"/api/notes", "/api/settings", "/api/access", "/uploads/x.png", "//uploads/x.png", "/uploadsx.png", "/x.png", "/mcp", "/api/fs/dirs", "/api/auth", "/API/notes", "/x/../api/notes"})
      CHECK(phone.Get(p)->status == 401);
    for (const char* p : {"/api/notes", "/mcp", "/api/access/pair", "/index.html"}) CHECK(phone.Post(p, "{}", J)->status == 401);
    CHECK(phone.Get("/")->status == 200);
    CHECK(phone.Get("/..%2foutside.png")->status != 200);
    CHECK(phone.Get("/api/notes", {{"Cookie", "synapse_session="}})->status == 401);
    CHECK(phone.Get("/api/notes", {{"Host", "localhost"}, {"X-Forwarded-For", "127.0.0.1"}})->status == 401);
    CHECK(json::parse(phone.Get("/api/status")->body).contains("vault") == false);

    const std::string code = json::parse(pc.Post("/api/access/pair", "{}", J)->body)["code"];
    CHECK(code.size() == 8);
    CHECK(phone.Post("/api/auth/pair", R"({"code":"AAAAAAAA","name":"x"})", J)->status == 403);
    CHECK(phone.Post("/api/auth/pair", {{"Origin", "http://evil.example"}}, json{{"code", code}}.dump(), J)->status == 403);
    auto paired = phone.Post("/api/auth/pair", json{{"code", code}, {"name", "My phone"}}.dump(), J);
    CHECK(paired->status == 200);
    const auto me = cookie(paired);
    CHECK(phone.Post("/api/auth/pair", json{{"code", code}}.dump(), J)->status == 403);  // only once
    CHECK(phone.Get("/api/notes", me)->status == 200);
    CHECK(phone.Get("/uploads/x.png", me)->body == "secret");
    CHECK(!json::parse(phone.Get("/api/settings", me)->body).contains("vault"));
    // requests that used to end the whole program
    std::string bad = "/api/folders?path=";
    for (int i = 0; i < 50; i++) {
      for (int k = 0; k < 115; k++) bad += "%FF";
      bad += "%2F";
    }
    phone.Delete(bad, me);
    const std::string deep = std::string(1000000, '[') + std::string(1000000, ']');
    CHECK(phone.Post("/api/notes", me, "{\"content\":" + deep + "}", J)->status == 400);
    CHECK(phone.Post("/api/notes", me, json{{"content", "{\"type\":\"doc\",\"content\":" + deep + "}"}}.dump(), J)->status == 400);
    CHECK(pc.Post("/mcp", deep, J)->status == 400);
    CHECK(pc.Get("/api/status")->status == 200);
    CHECK(phone.Post("/api/notes", me, R"({"title":"From the phone"})", J)->status == 201);
    auto saved = phone.Put("/api/settings", me, R"({"study":{"new_cards_per_day":7}})", J);
    CHECK(saved->status == 200 && !json::parse(saved->body).contains("files"));
    // not beyond the notes
    CHECK(phone.Put("/api/settings", me, R"({"vault":"/tmp/x"})", J)->status == 403);
    CHECK(phone.Put("/api/settings", me, R"({"study":{},"ai":{"base_url":"http://evil"}})", J)->status == 403);
    CHECK(phone.Get("/api/access", me)->status == 403);
    CHECK(phone.Post("/api/access/pair", me, "{}", J)->status == 403);
    CHECK(phone.Get("/api/fs/dirs", me)->status == 403);
    CHECK(phone.Post("/mcp", me, "{}", J)->status == 403);
    CHECK(json::parse(phone.Get("/api/auth/session", me)->body)["manage"] == false);
    // neither the token nor anything that opens the door is stored
    std::stringstream file;
    file << std::ifstream(dir / "desktop" / "access.json").rdbuf();
    const std::string token = me.find("Cookie")->second.substr(16);
    CHECK(token.size() == 64 && file.str().find(token) == std::string::npos);

    auto list = json::parse(pc.Get("/api/access")->body)["devices"];
    CHECK(list.size() == 1 && list[0]["name"] == "My phone" && !list[0].contains("hash"));
    CHECK(pc.Delete("/api/access/devices/" + list[0]["id"].get<std::string>())->status == 204);
    CHECK(phone.Get("/api/notes", me)->status == 401);  // out at once

    // a code dies after ten wrong guesses
    const std::string code2 = json::parse(pc.Post("/api/access/pair", "{}", J)->body)["code"];
    for (int i = 0; i < 10; i++) phone.Post("/api/auth/pair", R"({"code":"AAAAAAAA"})", J);
    CHECK(phone.Post("/api/auth/pair", json{{"code", code2}}.dump(), J)->status == 403);

    // a refused body is never read as another request on the same connection
    CHECK(phone.Post("/api/notes", "GET /api/auth/session HTTP/1.1\r\nHost: x\r\n\r\n", J)->get_header_value("Connection") == "close");

    // headers without end
    httplib::Headers many;
    for (int i = 0; i < 300; i++) many.emplace("X-" + std::to_string(i), "x");
    auto refused = httplib::Client("127.0.0.1", port).Get("/", many);
    CHECK(!refused || refused->status == 400);

    // somebody who keeps a request going forever does not keep the access open
    httplib::Client slow("127.0.0.1", port);
    std::atomic<bool> sending{false}, over{false};
    std::thread trickle([&] {
      slow.Post("/api/auth/pair", 1000000, [&](size_t, size_t, httplib::DataSink& sink) {
        sending = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return !over && sink.write(" ", 1);
      }, J);
    });
    while (!sending) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const auto before = std::chrono::steady_clock::now();
    CHECK(pc.Put("/api/access", R"({"lan":false})", J)->status == 200);
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(2));
    over = true;
    trickle.join();
    CHECK(!httplib::Client("127.0.0.1", port).Get("/"));
    CHECK(pc.Put("/api/access", R"({"lan":true})", J)->status == 200);  // and on again
    server.stop();
    t.join();
  }
  {
    SynapseServer server(options("server"));
    std::thread t([&] { server.run(); });
    httplib::Client c("127.0.0.1", server.wait_until_ready());
    CHECK(c.Put("/api/access", R"({"password":"short"})", J)->status == 400);
    CHECK(c.Get("/api/notes")->status == 200);
    auto set = c.Put("/api/access", R"({"password":"correct horse","name":"PC"})", J);
    CHECK(set->status == 200);
    const auto me = cookie(set);
    CHECK(c.Get("/api/notes")->status == 401);
    CHECK(c.Get("/api/status")->status == 200);
    CHECK(c.Get("/api/access", me)->status == 200);
    // paired through the network: no more rights on the main port than there
    {
      const int port = json::parse(c.Put("/api/access", me, R"({"lan":true})", J)->body)["lan"]["port"];
      const std::string code = json::parse(c.Post("/api/access/pair", me, "{}", J)->body)["code"];
      const auto phone = cookie(httplib::Client("127.0.0.1", port).Post("/api/auth/pair", json{{"code", code}}.dump(), J));
      CHECK(c.Get("/api/notes", phone)->status == 200);
      CHECK(c.Get("/api/access", phone)->status == 403);
      CHECK(c.Post("/api/access/keys", phone, "{}", J)->status == 403);
      CHECK(c.Put("/api/access", me, R"({"lan":false})", J)->status == 200);
    }
    CHECK(c.Get("/api/notes", {{"Host", "notes.example.com"}, *me.begin()})->status == 200);
    auto login = c.Post("/api/auth/login", R"({"password":"correct horse","name":"Laptop"})", J);
    CHECK(login->status == 200);
    const auto laptop = cookie(login);
    // programs: only the notes, through MCP or the API
    const std::string key = json::parse(c.Post("/api/access/keys", me, R"({"name":"Claude"})", J)->body)["token"];
    const httplib::Headers bearer{{"Authorization", "Bearer " + key}};
    CHECK(c.Post("/mcp", bearer, R"({"jsonrpc":"2.0","id":1,"method":"ping"})", J)->status == 200);
    CHECK(c.Get("/api/access", bearer)->status == 403);
    CHECK(c.Put("/api/settings", bearer, R"({"ai":null})", J)->status == 403);
    const std::string own = local_token(dir / "server", false);
    CHECK(c.Post("/mcp", {{"Authorization", "Bearer " + own}}, R"({"jsonrpc":"2.0","id":1,"method":"ping"})", J)->status == 200);
    // a new password signs the other browsers out
    CHECK(c.Put("/api/access", me, R"({"password":"another one"})", J)->status == 200);
    CHECK(c.Get("/api/notes", me)->status == 200);
    CHECK(c.Get("/api/notes", laptop)->status == 401);
    int limited = 0;
    for (int i = 0; i < 8; i++) limited += c.Post("/api/auth/login", R"({"password":"guess guess"})", J)->status == 429;
    CHECK(limited >= 2);
    CHECK(c.Post("/api/auth/logout", me, "", J)->status == 204);
    CHECK(c.Get("/api/notes", me)->status == 401);
    server.stop();
    t.join();
  }
  {
    // a damaged file must not turn the login off
    std::ofstream(dir / "server" / "access.json", std::ios::trunc) << R"({"password":"pbk)";
    SynapseServer server(options("server"));
    std::thread t([&] { server.run(); });
    httplib::Client c("127.0.0.1", server.wait_until_ready());
    CHECK(c.Get("/api/notes")->status == 401);
    CHECK(c.Post("/api/auth/login", R"({"password":""})", J)->status == 500);
    server.stop();
    t.join();
  }
  // value from Python's hashlib
  CHECK(secrets::base64_encode(secrets::pbkdf2_sha256("passwd", "salt", 1000)) == "+pwVjmeL/pQYmwsacHoJIWcv3J8R+peIBZad8xLCyO8=");
  fs::remove_all(dir);
}

static void test_mock_exams() {
  namespace fs = std::filesystem;
  using mock_exam::check;
  // grading by comparison
  CHECK(check("basic", {{"back", "Die Mitochondrien"}}, "mitochondrien.") == 2);
  CHECK(check("basic", {{"back", "ÄTHER"}}, "äther") == 2);
  CHECK(check("basic", {{"back", "3.14"}}, "3,14") == 2);
  CHECK(!check("basic", {{"back", "-5"}}, "5"));  // the user decides
  CHECK(!check("basic", {{"back", "x"}}, "  "));
  CHECK(!check("basic", {{"back", "x"}}, json::array({"x"})));
  const json cloze = {{"segments", {{{"text", "Die "}}, {{"cloze", "A"}}, {{"text", " und "}}, {{"cloze", "[[B|C]]"}}}}};
  CHECK(check("cloze", cloze, {"a", "c"}) == 2 && check("cloze", cloze, {"a", ""}) == 1 && check("cloze", cloze, {"x", "y"}) == 0);
  CHECK(!check("cloze", cloze, {"", ""}) && !check("cloze", cloze, "a"));
  const json list = {{"items", {"Prophase", "Metaphase"}}};
  CHECK(check("list", list, "- metaphase\n2. Prophase") == 2 && check("list", list, "Prophase") == 1 && !check("list", list, "?"));
  CHECK(!check("occlusion", {{"masks", {{{"id", "a"}}}}}, {"x"}));  // no label to compare with
  CHECK(mock_exam::without_answer("cloze", cloze).dump().find('A') == std::string::npos);

  // spread over the notes, weak cards more often, never both directions of one line
  std::mt19937 rng{7};
  std::vector<Card> cards;
  const int64_t now = 1'700'000'000'000;
  for (int i = 0; i < 60; ++i) {
    Card c{i + 1, i < 50 ? 1 : i < 55 ? 2 : 3, "", "basic", "f" + std::to_string(i), {{"back", "b"}}, {}};
    c.sched.state = fsrs::State::Review;
    c.sched.last_review = now - 86'400'000;
    c.sched.stability = i % 2 ? 1000 : 0.05;  // even = weak
    cards.push_back(c);
  }
  cards.push_back({100, 3, "", "reverse", "b", {{"back", "f59"}}, {}});
  CHECK(mock_exam::question_count(cards) == 60);
  int weak = 0, strong = 0;
  for (int run = 0; run < 50; ++run) {
    std::set<int64_t> notes, ids;
    for (const auto& c : mock_exam::draw(cards, 10, now, rng)) {
      notes.insert(c.note_id);
      ids.insert(c.id);
      (c.id % 2 ? weak : strong)++;
    }
    CHECK(ids.size() == 10 && notes.size() == 3);
    CHECK(!(ids.count(60) && ids.count(100)));
  }
  CHECK(weak > strong && strong > 20);
  CHECK(mock_exam::draw(cards, 200, now, rng).size() == 60);
  CHECK(mock_exam::draw({}, 5, now, rng).empty());

  // a whole test
  const fs::path dir = fs::temp_directory_path() / ("synapse-mock-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);
    auto status = [](auto&& f) {
      try {
        f();
      } catch (const ServiceError& e) {
        return e.status;
      }
      return 200;
    };
    const int64_t a = svc.create_note_markdown("Bio", "Frage eins >> GEHEIM1\n\nFrage zwei >> GEHEIM2")["id"];
    const int64_t b = svc.create_note_markdown("Leer", "nichts")["id"];
    const int64_t empty = svc.create_exam({{"name", "E"}, {"date", "2099-01-01"}, {"note_ids", {b}}})["id"];
    CHECK(status([&] { svc.start_mock_test(empty, json::object()); }) == 409);
    const int64_t exam = svc.create_exam({{"name", "K"}, {"date", "2099-01-01"}, {"note_ids", {a, b}}})["id"];
    for (json bad : {json{{"questions", 0}}, json{{"questions", "5"}}, json{{"minutes", 1e300}}, json{{"minutes", -1}}, json{{"questions", 9999}}})
      CHECK(status([&] { svc.start_mock_test(exam, bad); }) == 400);
    CHECK(status([&] { svc.start_mock_test(999, json::object()); }) == 404);

    json t = svc.start_mock_test(exam, {{"questions", 20}, {"minutes", 5}});
    const int64_t id = t["id"];
    CHECK(t["items"].size() == 2 && t["remaining_ms"].get<int64_t>() > 290'000);
    CHECK(t.dump().find("GEHEIM") == std::string::npos && t.dump().find("Bio") == std::string::npos);
    CHECK(status([&] { svc.start_mock_test(exam, json::object()); }) == 409);  // one at a time
    CHECK(status([&] { svc.grade_mock_test(id, {{"grades", json::array()}}); }) == 409);
    const int one = t["items"][0]["front"] == "Frage eins" ? 0 : 1;
    svc.save_mock_answer(id, {{"position", one}, {"answer", "geheim1"}});
    CHECK(status([&] { svc.save_mock_answer(id, {{"position", 7}, {"answer", "x"}}); }) == 404);
    CHECK(status([&] { svc.save_mock_answer(id, {{"position", 0}, {"answer", {1}}}); }) == 400);
    CHECK(status([&] { svc.save_mock_answer(id, {{"position", 0}, {"answer", std::string(30'000, 'x')}}); }) == 400);

    t = svc.finish_mock_test(id);
    CHECK(t["items"][one]["grade"] == 2 && t["items"][one]["automatic"] == true && t["items"][1 - one]["grade"].is_null());
    CHECK(t["score"].is_null() && t.dump().find("GEHEIM2") != std::string::npos);
    CHECK(status([&] { svc.save_mock_answer(id, {{"position", 0}, {"answer", "x"}}); }) == 409);
    CHECK(status([&] { svc.schedule_mock_test(id); }) == 409);  // not graded yet
    CHECK(status([&] { svc.grade_mock_test(id, {{"grades", {{{"position", 0}, {"grade", 3}}}}}); }) == 400);
    json s = svc.grade_mock_test(id, {{"grades", {{{"position", 1 - one}, {"grade", 1}}}}});
    CHECK(s["score"] == 0.75);
    CHECK(svc.review_stats({})["reviewed_today"] == 0);  // results alone change nothing
    json used = svc.schedule_mock_test(id);
    CHECK(used["updated"] == 2 && svc.review_stats({})["reviewed_today"] == 2);
    CHECK(status([&] { svc.schedule_mock_test(id); }) == 409);  // once

    CHECK(svc.mock_test_json(id)["can_schedule"] == false);

    // a test whose time ran out while the browser was closed is over, with the answers it had
    const auto late = store.create_mock_test(exam, now_ms() - 100'000, now_ms() - 60'000, store.cards_in({exam, ""}));
    CHECK(svc.mock_test_json(*late)["finished_at"].is_number());
    const auto old = store.create_mock_test(exam, now_ms() - 3 * 86'400'000, 0, store.cards_in({exam, ""}));
    store.finish_mock_test(*old, now_ms() - 2 * 86'400'000, [](auto&&...) { return std::optional<int>(2); });
    CHECK(status([&] { svc.schedule_mock_test(*old); }) == 409);  // says nothing about today
    svc.delete_mock_test(*old);
    svc.delete_note(a);  // results outlive the note
    CHECK(svc.mock_test_json(id)["items"][0]["note_exists"] == false);
    json all = svc.list_mock_tests(exam);
    CHECK(all["available"] == 0 && all["tests"].size() == 2 && all["tests"][0]["score"] == 0.75);
    svc.delete_exam(exam);
    CHECK(status([&] { svc.mock_test_json(id); }) == 404);
  }
  fs::remove_all(dir);
}

static void test_daily_notes() {
  namespace fs = std::filesystem;
  CHECK(Day::parse("2024-02-29") && Day::parse("2026-12-21")->iso() == "2026-12-21");
  for (const char* bad : {"2026-02-29", "2026-13-01", "2026-1-1", "0000-01-01", "2026-12-2x", "../../../..", ""}) CHECK(!Day::parse(bad));
  const fs::path dir = fs::temp_directory_path() / ("synapse-daily-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);
    int saved = 0;
    svc.on_note_options = [&](const Service::NoteOptions&) { ++saved; };

    // two devices at the same moment, in different languages: one note
    std::set<int64_t> ids;
    std::mutex mu;
    std::vector<std::thread> devices;
    for (int i = 0; i < 8; ++i)
      devices.emplace_back([&, i] {
        const int64_t id = svc.open_daily("2026-12-21", "10:00", i % 2 ? "de" : "en")["id"];
        std::lock_guard lock(mu);
        ids.insert(id);
      });
    for (auto& t : devices) t.join();
    const std::string folder = svc.note_options().daily_folder;
    CHECK(ids.size() == 1 && saved == 1 && store.list().size() == 1);
    CHECK((folder == "Tagebuch" || folder == "Journal") && fs::exists(dir / "vault" / folder / "2026-12-21.md"));

    // the folder follows a rename, and an old note is found in another folder
    svc.rename_folder(folder, "Mein Leben");
    CHECK(svc.note_options().daily_folder == "Mein Leben");
    CHECK(svc.open_daily("2026-12-21", "10:00", "de")["created"] == false);
    svc.set_note_options({"../Neu/./Tage", "", ""});
    CHECK(svc.note_options().daily_folder == "Neu/Tage");
    CHECK(svc.open_daily("2026-12-21", "10:00", "de")["created"] == false);
    CHECK(svc.open_daily("2026-12-22", "10:00", "de")["created"] == true && fs::exists(dir / "vault/Neu/Tage/2026-12-22.md"));

    // a file another app has just written is opened, not duplicated
    std::ofstream(dir / "vault/Neu/Tage/2026-12-23.md") << "aus Obsidian\n";
    json other = svc.open_daily("2026-12-23", "10:00", "de");
    CHECK(other["created"] == false && svc.note_markdown(other["id"]).find("aus Obsidian") == 0);
    try {
      svc.open_daily("2026-02-30", "10:00", "de");
      CHECK(false);
    } catch (const ServiceError& e) {
      CHECK(e.status == 400);
    }
  }
  fs::remove_all(dir);
}

static void test_templates() {
  namespace fs = std::filesystem;
  const TemplateValues v{"Zelle", *Day::parse("2026-12-31"), 14, 5, true};
  CHECK(fill_template("{{title}} {{date}} {{ Time }}", v) == "Zelle 2026-12-31 14:05");
  CHECK(fill_template("{{date:dddd, D. MMMM YYYY}} {{time:H [Uhr] mm}}", v) == "Donnerstag, 31. Dezember 2026 14 Uhr 05");
  CHECK(fill_template("{{yesterday}} {{tomorrow:DD.MM.YY}}", v) == "2026-12-30 01.01.27");
  CHECK(fill_template("{{date:MMM Do, h:mm A}}", {"", v.day, 14, 5, false}) == "Dec 31st, 2:05 PM");
  CHECK(fill_template("Die {{Zelle}} am {{date", v) == "Die {{Zelle}} am {{date");  // gaps stay gaps
  CHECK(fill_template("{{title}}", {"a {{b}} {{{{c", v.day}) == "a {b} {c");
  CHECK(fill_template_doc(doc({para("{{title}}")}), {"", v.day})["content"][0]["content"].empty());

  const fs::path dir = fs::temp_directory_path() / ("synapse-templates-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);
    svc.set_note_options({});
    const int64_t tpl = svc.create_note_markdown("Tag", "# {{date}}\n\nDie {{Zelle}} >> lebt\n\nGelernt: {{title}}", "Vorlagen")["id"];
    const int64_t real = svc.create_note_markdown("Echt", "a >> b", "Uni")["id"];
    const int64_t exam = svc.create_exam({{"name", "K"}, {"date", "2099-01-01"}, {"note_ids", {tpl, real}}})["id"];

    // nothing of a template is studied, counted or asked
    CHECK(svc.review_queue({}).size() == 1 && svc.review_stats({})["total"] == 1 && svc.review_stats({0, "Vorlagen"})["total"] == 0);
    CHECK(svc.note_cards(tpl).empty() && svc.mastery().size() == 1 && svc.get_exam(exam)["progress"]["cards"] == 1);
    CHECK(svc.list_mock_tests(exam)["available"] == 1);

    // renaming template or folder keeps both working
    svc.set_note_options({"", "Vorlagen/Tag.md", ""});
    svc.update_note(tpl, "Mein Tag", store.get(tpl)->content);
    CHECK(svc.note_options().daily_template == "Vorlagen/Mein Tag.md");
    svc.rename_folder("Vorlagen", "Muster");
    CHECK(svc.note_options().daily_template == "Muster/Mein Tag.md" && svc.template_folders() == std::vector<std::string>{"Muster"});
    CHECK(svc.review_stats({})["total"] == 1);

    const int64_t day = svc.open_daily("2026-12-21", "09:30", "de")["id"];
    const std::string md = svc.note_markdown(day);
    CHECK(md.find("# 2026-12-21") == 0 && md.find("Gelernt: 2026-12-21") != std::string::npos);
    CHECK(svc.note_cards(day).size() == 1);  // only the real gap
    svc.delete_note(tpl);  // no template any more: an empty note, not an error
    CHECK(svc.note_markdown(svc.open_daily("2026-12-22", "09:30", "de")["id"]).empty());
    for (const char* now : {"", "2026-12-21", "2026-12-21T25:00", "2026-12-21T1x:00", "2026-02-30T10:00"}) {
      int status = 200;
      try {
        svc.render_template(real, "", now, "de");
      } catch (const ServiceError& e) {
        status = e.status;
      }
      CHECK(status == 400);
    }
    // moved out of the folder, its cards count again
    const int64_t other = svc.create_note_markdown("X", "q >> a", "Muster")["id"];
    CHECK(svc.note_cards(other).empty());
    svc.move_note(other, "Uni");
    CHECK(svc.note_cards(other).size() == 1);
  }
  fs::remove_all(dir);
}

int main() {
  test_templates();
  test_daily_notes();
  test_mock_exams();
  test_access();
  test_secrets();
  test_sha256();
  test_wikilinks();
  test_plain_text();
  test_cards();
  test_fsrs();
  test_markdown_export();
  test_markdown_import();
  test_exam_scheduling();
  test_markdown_blocks();
  test_markdown_math();
  test_explain();
  test_vault_scopes();
  if (failures) {
    std::cerr << failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "all tests passed\n";
}
