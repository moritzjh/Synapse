// Small self-contained test runner (no external framework).
#include <miniz/miniz.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <thread>
#include <unistd.h>
#if !defined(_WIN32)
#include <csignal>
#include <sys/resource.h>
#endif

#include <httplib.h>

#include "ai.hpp"
#include "access.hpp"
#include "backups.hpp"
#include "update_signature.hpp"
#include "ask.hpp"
#include "brain.hpp"
#include "canvas_files.hpp"
#include "settings.hpp"
#include "content.hpp"
#include "server.hpp"
#include "explain.hpp"
#include "fsrs.hpp"
#include "markdown.hpp"
#include "mock_exam.hpp"
#include "note_templates.hpp"
#include "offline.hpp"
#include "pdf_notes.hpp"
#include "scans.hpp"
#include "unzip.hpp"
#include "service.hpp"
#include "sha256.hpp"
#include "note_model.hpp"
#include "secrets.hpp"
#include "similar_notes.hpp"
#include "wiki.hpp"
#include "wikilinks.hpp"
#include "test_security.hpp"
#include "test_sync.hpp"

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
// a list, not json: compilers disagree whether json({x}) is an array with x or x itself
using Nodes = std::initializer_list<json>;
json item(Nodes content) { return {{"type", "listItem"}, {"content", std::vector<json>(content)}}; }
json bullets(Nodes items) { return {{"type", "bulletList"}, {"content", std::vector<json>(items)}}; }
json doc(Nodes blocks) { return {{"type", "doc"}, {"content", std::vector<json>(blocks)}}; }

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
  // inline code is never syntax, but stays in the text
  CHECK(extract_cards(markdown_to_doc("Ein `>>` dazwischen, mit `::` oder `{{Wort}}`.")).empty());
  const auto code = extract_cards(markdown_to_doc("Was macht `a >> b`? >> Es schiebt `x :: y`\n\nDas `{{a}}` ist {{offen}}."));
  CHECK(code.size() == 2 && code[0].front == "Was macht a >> b?" && code[0].data["back"] == "Es schiebt x :: y");
  CHECK(code.size() == 2 && code[1].kind == "cloze" && code[1].front == "Das {{a}} ist […].");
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

// Small vectors that can be checked by hand; the real ones come from a model, see scripts/model-eval.
void test_similar_notes() {
  using V = std::vector<float>;
  using I8 = std::vector<std::vector<int8_t>>;
  const auto ids = [](const SimilarNotes::Scored& s) {
    std::vector<int64_t> out;
    for (const auto& [id, _] : s) out.push_back(id);
    return out;
  };
  const auto score = [](const SimilarNotes& n, int64_t a, int64_t b) {
    for (const auto& [id, s] : n.similar(a, 9))
      if (id == b) return s;
    return 0.f;
  };
  const auto near = [](float a, float b) { return std::abs(a - b) < 0.02f; };
  const auto always = [] { return true; };
  using Ids = std::vector<int64_t>;

  // the closest first, nothing below the threshold, nothing for unknown notes
  const std::unordered_map<int64_t, V> notes = {{1, {1, 0, 0}}, {2, {.8f, .6f, 0}}, {3, {.6f, .8f, 0}}, {4, {0, 0, 1}}};
  SimilarNotes n(notes, {}, .5f);
  CHECK(ids(n.similar(1, 9)) == Ids({2, 3}));
  CHECK(ids(n.similar(1, 1)) == Ids({2}));
  CHECK(n.similar(4, 9).empty() && n.similar(99, 9).empty());
  CHECK(near(score(n, 1, 2), .8f) && near(score(n, 1, 3), .6f));
  CHECK(SimilarNotes().similar(1, 9).empty());

  // what does not fit is left out on both sides, and what is like it moves away
  SimilarNotes sorted = n;
  sorted.set_unlike({{2, 1}, {1, 99}});
  CHECK(ids(sorted.similar(1, 9)) == Ids({3}) && ids(sorted.similar(2, 9)) == Ids({3}));
  CHECK(score(sorted, 1, 3) < score(n, 1, 3) - .05f);
  sorted.set_unlike({});
  CHECK(sorted.similar(1, 9) == n.similar(1, 9));

  // a link brings what is similar to the linked note closer; without similarity it changes nothing
  SimilarNotes linked = n;
  linked.set_links({{1, 3}});
  CHECK(near(score(linked, 1, 2), .8f + .2f * .96f) && near(score(linked, 2, 1), score(linked, 1, 2)));
  linked.set_links({{1, 4}});
  CHECK(linked.similar(1, 9) == n.similar(1, 9));

  // a page that links to everything says nothing
  std::unordered_map<int64_t, V> many = notes;
  SimilarNotes::Pairs index{{1, 3}};
  for (int64_t i = 10; i < 20; ++i) many[i] = {0, 0, 1}, index.emplace_back(1, i);
  SimilarNotes hub(many, {}, .5f);
  hub.set_links(index);
  CHECK(near(score(hub, 1, 2), .8f));

  // a note like which there are many moves away from everything, but not in a small vault
  std::unordered_map<int64_t, V> twenty = {{1, {1, 0, 0}}, {2, {.8f, .6f, 0}}};
  SimilarNotes::Space crowded;
  crowded.crowd_share = .5f;
  CHECK(near(score(SimilarNotes(twenty, crowded, .3f), 1, 2), .8f));
  for (int64_t i = 10; i < 30; ++i) twenty[i] = {.8f, 0, .6f};
  CHECK(near(score(SimilarNotes(twenty, {}, .3f), 1, 2), .8f));
  CHECK(near(score(SimilarNotes(twenty, crowded, .3f), 1, 2), .8f - .5f * (.8f + .64f) / 2));

  // passages: two long notes that share one of their two subjects are half similar, whatever their mean says
  SimilarNotes parts(std::unordered_map<int64_t, V>{{1, {.7f, .7f, 0}}, {2, {.7f, 0, .7f}}, {3, {1, 0, 0}}}, {}, .4f);
  const I8 a = {{100, 0, 0}, {0, 100, 0}}, b = {{0, 0, 50}, {50, 0, 0}};
  parts.set_passages(1, a);
  parts.set_passages(2, b);
  CHECK(near(score(parts, 1, 2), .5f));
  CHECK(near(score(parts, 1, 3), .75f));  // (1 + 0) / 2 and 1
  CHECK(SimilarNotes::closest({}, a, b) == std::make_pair(size_t(0), size_t(1)));
  parts.set_passages(1, {a[0]});  // one passage is the note itself
  CHECK(near(score(parts, 1, 3), .7f / std::sqrt(.98f)) || near(score(parts, 1, 3), .7f));

  // a new note and a changed one
  n.put(5, {0, 0, 1});
  CHECK(ids(n.similar(4, 9)) == Ids({5}) && n.size() == 5);
  n.put(5, {1, 0, 0});
  CHECK(n.similar(4, 9).empty() && ids(n.similar(1, 9)) == Ids({5, 2, 3}));

  // the space: centre, language and the directions that count less
  SimilarNotes::Space space;
  space.centre = {1, 1, 1};
  space.language = {0, 1, 0};
  const V placed = space.place({4, 9, 5});
  CHECK(near(placed[0], .6f) && near(placed[1], 0) && near(placed[2], .8f));
  space.in = {1, 0, 0}, space.out = {-.5f, 0, 0};  // half of the first number
  const V damped = space.place({4, 9, 5});
  CHECK(near(damped[0] / damped[2], .375f));

  // all() finds the same as similar(), also with more notes than a block, passages and links
  std::unordered_map<int64_t, V> crowd;
  unsigned seed = 7;
  const auto next = [&] { return static_cast<float>((seed = seed * 1103515245u + 12345u) >> 16 & 255) - 128.f; };
  for (int64_t i = 1; i <= 300; ++i) crowd[i] = {next(), next(), next(), next()};
  space = {};
  space.centre = {1, 2, 3, 4};
  space.crowd_share = .3f;
  SimilarNotes c(crowd, space, .6f);
  for (int64_t i = 1; i <= 300; i += 7) c.set_passages(i, {{int8_t(i % 90), 5, 9, 1}, {3, int8_t(i % 70), 2, 8}, {1, 1, 1, int8_t(i % 50 + 1)}});
  c.set_links({{1, 2}, {5, 9}, {8, 200}});
  c.set_unlike({{3, 4}, {8, 9}});
  size_t seen = 0;
  bool equal = true;
  std::vector<float> crowds;
  CHECK(c.all(5, [&](int64_t id, const SimilarNotes::Scored& s) { ++seen, equal = equal && s == c.similar(id, 5); }, always, &crowds));
  CHECK(seen == 300 && equal && crowds.size() == 300);
  SimilarNotes known_crowds = c;
  known_crowds.set_crowds(crowds);
  CHECK(known_crowds.similar(8, 5) == c.similar(8, 5) && known_crowds.similar(77, 5) == c.similar(77, 5));
  CHECK(!c.all(5, [](int64_t, const SimilarNotes::Scored&) {}, [] { return false; }));

  // what is shipped for a model has the size of its vectors
  for (const auto& [name, dim] : {std::pair{"multilingual-e5-small", 384}, {"multilingual-e5-small-q8", 384}, {"paraphrase-multilingual-mpnet-q8", 768}, {"bekko-embedding-v1-a25m", 384}}) {
    const auto m = note_model(name, dim);
    CHECK(m && note_model_threshold(name, dim).value_or(0) > 0 && !m->in.empty() && m->in.size() % size_t(dim) == 0 && m->in.size() == m->out.size());
    CHECK(!note_model(name, 100));
  }
  CHECK(!note_model("something else", 384));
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
    // a forgotten card is not due yet, but there for somebody who asks for it
    svc.review_card(svc.review_queue({0, "Uni"})[0]["id"], 1);
    CHECK(svc.review_queue({0, "Uni"}).size() == 1);
    CHECK(svc.review_queue({0, "Uni"}, 100, false, true).size() == 2);
    svc.review_card(svc.review_queue({0, "Unikram"})[0]["id"], 4);  // learned: not before its day
    CHECK(svc.review_queue({0, "Unikram"}, 100, false, true).empty());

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
// A database as version 0.3 (schema 6) left it.
constexpr const char* kSchema6 = R"sql(
  CREATE TABLE notes (id INTEGER PRIMARY KEY, title TEXT NOT NULL, content TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL, text TEXT NOT NULL DEFAULT '');
  CREATE TABLE wikilinks (source_id INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE, target_title TEXT NOT NULL COLLATE NOCASE,
    PRIMARY KEY (source_id, target_title));
  CREATE VIRTUAL TABLE notes_fts USING fts5(title, text, content='notes', content_rowid='id', tokenize='unicode61 remove_diacritics 2');
  CREATE TRIGGER notes_ai AFTER INSERT ON notes BEGIN INSERT INTO notes_fts(rowid, title, text) VALUES (new.id, new.title, new.text); END;
  CREATE TRIGGER notes_ad AFTER DELETE ON notes BEGIN
    INSERT INTO notes_fts(notes_fts, rowid, title, text) VALUES ('delete', old.id, old.title, old.text); END;
  CREATE TRIGGER notes_au AFTER UPDATE ON notes BEGIN
    INSERT INTO notes_fts(notes_fts, rowid, title, text) VALUES ('delete', old.id, old.title, old.text);
    INSERT INTO notes_fts(rowid, title, text) VALUES (new.id, new.title, new.text); END;
  CREATE TABLE embeddings (note_id INTEGER PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE, model TEXT NOT NULL, version INTEGER NOT NULL, vec BLOB NOT NULL);
  CREATE TABLE semantic_links (a INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE, b INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
    score REAL NOT NULL, PRIMARY KEY (a, b));
  CREATE TABLE cards (id INTEGER PRIMARY KEY, note_id INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE, key TEXT NOT NULL, kind TEXT NOT NULL,
    front TEXT NOT NULL, data TEXT NOT NULL, position INTEGER NOT NULL, created_at INTEGER NOT NULL, state INTEGER NOT NULL DEFAULT 0,
    stability REAL NOT NULL DEFAULT 0, difficulty REAL NOT NULL DEFAULT 0, due INTEGER NOT NULL DEFAULT 0, last_review INTEGER NOT NULL DEFAULT 0,
    reps INTEGER NOT NULL DEFAULT 0, lapses INTEGER NOT NULL DEFAULT 0, UNIQUE (note_id, key));
  CREATE TABLE review_log (id INTEGER PRIMARY KEY, card_id INTEGER NOT NULL REFERENCES cards(id) ON DELETE CASCADE, ts INTEGER NOT NULL,
    rating INTEGER NOT NULL, state_before INTEGER NOT NULL);
  CREATE TABLE exams (id INTEGER PRIMARY KEY, name TEXT NOT NULL, date INTEGER NOT NULL, created_at INTEGER NOT NULL);
  CREATE TABLE exam_notes (exam_id INTEGER NOT NULL REFERENCES exams(id) ON DELETE CASCADE, note_id INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
    PRIMARY KEY (exam_id, note_id));
  CREATE TABLE vault_files (note_id INTEGER PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE, path TEXT NOT NULL UNIQUE, hash TEXT NOT NULL, mtime INTEGER NOT NULL);
  CREATE TABLE folder_meta (path TEXT PRIMARY KEY, color TEXT NOT NULL DEFAULT '', icon TEXT NOT NULL DEFAULT '');
  CREATE TABLE explain_attempts (id INTEGER PRIMARY KEY, note_id INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE, ts INTEGER NOT NULL, score REAL NOT NULL);
  CREATE TABLE card_embeddings (card_id INTEGER PRIMARY KEY REFERENCES cards(id) ON DELETE CASCADE, model TEXT NOT NULL, text TEXT NOT NULL, vec BLOB NOT NULL);
  INSERT INTO notes(id, title, content, created_at, updated_at, text) VALUES (3, 'Zelle', 'Kern >> Steuerzentrale', 1000, 2000, 'Kern >> Steuerzentrale'),
    (4, 'Mitose', 'Phasen', 1000, 2000, 'Phasen');
  INSERT INTO cards(id, note_id, key, kind, front, data, position, created_at, state, stability, reps) VALUES (7, 3, 'k', 'basic', 'Kern', '{}', 0, 1000, 2, 3.5, 1);
  INSERT INTO review_log(card_id, ts, rating, state_before) VALUES (7, 1500, 3, 0);
  INSERT INTO exams VALUES (1, 'Bio', 99, 1000);
  INSERT INTO exam_notes VALUES (1, 3);
  INSERT INTO folder_meta VALUES ('Bio', 'green', '');
  PRAGMA user_version = 6;
)sql";

void test_history() {
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / ("synapse-history-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  auto count = [](const std::vector<Change>& c, const std::string& kind, const std::string& op) {
    return std::count_if(c.begin(), c.end(), [&](const Change& x) { return x.kind == kind && x.op == op; });
  };
  {
    // an existing database: everything stays, notes and exams get ids, the change log starts with all of it
    { Db old((dir / "old.db").string()); old.exec(kSchema6); }
    std::string uid;
    {
      NoteStore s((dir / "old.db").string());
      CHECK(s.list().size() == 2 && s.get(3)->content == "Kern >> Steuerzentrale" && s.get(3)->updated_at == 2000);
      CHECK(s.note_cards(3).size() == 1 && s.note_cards(3)[0].sched.reps == 1);
      CHECK(s.search("Steuerz", 5).size() == 1);
      uid = s.uid(3);
      CHECK(uid.size() == 32 && s.uid(4).size() == 32 && uid != s.uid(4));
      auto c = s.changes(0);
      CHECK(count(c, "note", "put") == 2 && count(c, "exam", "put") == 1 && count(c, "card", "put") == 1 && count(c, "folder_meta", "put") == 1);
      CHECK(s.list_exams().size() == 1 && s.list_exams()[0].note_ids.size() == 1);
    }
    const auto before = [&] { NoteStore s((dir / "old.db").string()); return std::pair{s.uid(3), s.changes(0).size()}; }();
    CHECK(before.first == uid && before.second == 5);  // the second start changes nothing
  }

  NoteStore store((dir / "t.db").string());
  SemanticIndex semantic(store, nullptr);
  Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
  Service svc(store, semantic, vault);
  auto text = [&](int64_t id) { return svc.note_markdown(id); };
  auto wait = [] { std::this_thread::sleep_for(std::chrono::milliseconds(3)); };  // versions have different times
  const std::string page(900, 'x');

  // names Windows keeps for devices: the title stays, the file gets another one
  for (const auto& [title, file] : std::vector<std::pair<const char*, const char*>>{{"CON", "CON-.md"}, {"nul", "nul-.md"}, {"Com1.txt", "Com1-.txt.md"}, {"Console", "Console.md"}, {"com10", "com10.md"}}) {
    const int64_t n = svc.create_note_markdown(title, "x")["id"];
    CHECK(fs::exists(dir / "vault" / file));
    vault.scan();
    CHECK(store.get(n)->title == title);
    svc.delete_note(n);
  }
  svc.purge_trash("all");
  CHECK(CanvasFiles(dir / "vault").create("", "aux", "{}")["path"] == "aux-.canvas");
  {
    // a device that was removed while it was still busy does not come back as an entry without a name
    Settings file(dir / "some.json");
    file.update({{"devices", {{"a1", {{"name", "Phone"}}}}}});
    file.update_existing("/devices/a1", {{"last_seen", 5}});
    CHECK(file.get()["devices"]["a1"] == json({{"name", "Phone"}, {"last_seen", 5}}));
    file.update({{"devices", {{"a1", nullptr}}}});
    file.update_existing("/devices/a1", {{"last_seen", 6}});
    CHECK(!file.get()["devices"].contains("a1"));
  }

  const int64_t id = svc.create_note_markdown("Zelle", "Eins", "Bio")["id"];
  const std::string uid = store.uid(id);
  // edits shortly after another are one step, not one version each
  for (int i = 0; i < 20; i++) svc.update_note_markdown(id, "Zelle", "Eins" + std::string(i, 'a'));
  CHECK(store.versions(id).empty());
  svc.update_note_markdown(id, "Zelle", page);
  wait();
  svc.update_note_markdown(id, "Zelle", "Rest");  // a large deletion
  CHECK(store.versions(id).size() == 1 && store.versions(id)[0].reason == "removed");
  CHECK(svc.version(id, store.versions(id)[0].id)["content"].get<std::string>().find(page) != std::string::npos);
  // … also bit by bit
  svc.update_note_markdown(id, "Zelle", page + "y");
  wait();
  for (size_t n = 880; n > 100; n -= 60) svc.update_note_markdown(id, "Zelle", page.substr(0, n));
  bool found = false;
  for (const auto& v : store.versions(id)) found |= svc.version(id, v.id)["content"].get<std::string>().find(page + "y") != std::string::npos;
  CHECK(found);

  // restoring keeps what was there, and can be undone
  svc.update_note_markdown(id, "Zelle", "Vor dem Zurückholen");
  wait();
  int64_t wanted = 0;
  for (const auto& v : store.versions(id))
    if (svc.version(id, v.id)["content"].get<std::string>().find(page + "y") != std::string::npos) wanted = v.id;
  const int64_t undo = svc.restore_version(id, wanted)["undo"];
  CHECK(text(id).find(page + "y") == 0 && undo > 0);
  svc.restore_version(id, undo);
  CHECK(text(id).find("Vor dem Zurückholen") == 0);

  // written elsewhere since the editor loaded the note
  size_t had = store.versions(id).size();
  svc.update_note_markdown(id, "Zelle", "Vom Handy", {"ai", true});
  CHECK(store.versions(id).size() == had);  // that text was kept already by restoring it
  svc.update_note(id, "Zelle", "Vom Rechner", {"edit", false, 5});
  CHECK(store.versions(id).size() == had + 1);
  // an edit in another app
  svc.update_note_markdown(id, "Zelle", "Hier geschrieben");
  wait();
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));  // mtime granularity
  std::ofstream(dir / "vault/Bio/Zelle.md", std::ios::app) << "\n\nDort geschrieben\n";
  vault.scan();
  CHECK(text(id).find("Dort") != std::string::npos);
  CHECK(store.versions(id)[0].reason == "file" && store.uid(id) == uid);
  // nothing of all this shows up in the file
  std::ifstream file(dir / "vault/Bio/Zelle.md");
  std::string raw((std::istreambuf_iterator<char>(file)), {});
  CHECK(raw.find(uid) == std::string::npos);

  // large texts share what is the same
  std::string book;
  for (int i = 0; i < 4000; i++) book += "Absatz " + std::to_string(i * 7919) + " mit etwas Text.\n\n";
  const int64_t big = svc.create_note_markdown("Buch", book)["id"];
  store.keep_version(big, "import");
  const int64_t one = store.history_bytes();
  for (int i = 0; i < 10; i++) {
    svc.update_note_markdown(big, "Buch", "Neu " + std::to_string(i) + "\n\n" + book);
    store.keep_version(big, "import");
  }
  CHECK(store.versions(big).size() == 11);
  CHECK(store.history_bytes() < one * 13 / 10);
  CHECK(json::parse(svc.version(big, store.versions(big).back().id)["content"].get<std::string>()) == markdown_to_doc(book));

  // older versions are thinned out; the size limit leaves at least the latest one of every note
  const int64_t day = 86'400'000;
  store.prune_history(now_ms() + 2 * day, History::kMaxBytes);
  CHECK(store.versions(big).size() == 11);  // kept for a reason: a week
  store.prune_history(now_ms() + 10 * day, History::kMaxBytes);
  CHECK(store.versions(big).size() <= 2 && !store.versions(big).empty());
  CHECK(svc.version(big, store.versions(big)[0].id)["content"].get<std::string>().find("Neu 9") != std::string::npos);
  store.prune_history(now_ms(), 1);
  CHECK(store.versions(big).size() == 1 && store.versions(id).size() == 1);

  // cards: progress survives removing the question and deleting the note
  const int64_t kern = svc.create_note_markdown("Kern", "DNA >> Erbgut\n\nHülle >> Schutz", "Bio")["id"];
  const int64_t card = store.note_cards(kern)[0].id;
  svc.review_card(card, 3);
  const auto due = store.note_cards(kern)[0].sched.due;
  // a number may have been given to another card meanwhile
  try { svc.review_card(card, 1, "other/card"); CHECK(false); } catch (const ServiceError& e) { CHECK(e.status == 404); }
  CHECK(store.note_cards(kern)[0].sched.due == due);
  svc.update_note_markdown(kern, "Kern", "Hülle >> Schutz");
  CHECK(store.note_cards(kern).size() == 1);
  svc.update_note_markdown(kern, "Kern", "DNA >> Erbgut\n\nHülle >> Schutz");
  CHECK(store.note_cards(kern)[0].sched.due == due && svc.review_stats({})["reviewed_today"] == 1);
  const int64_t exam = svc.create_exam({{"name", "Bio"}, {"date", "2099-01-01"}, {"note_ids", {kern}}})["id"];

  // deleting and restoring: same note, progress, exam and front matter
  const std::string kern_uid = store.uid(kern);
  {
    std::ifstream in(dir / "vault/Bio/Kern.md");
    std::string t((std::istreambuf_iterator<char>(in)), {});
    in.close();
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    std::ofstream(dir / "vault/Bio/Kern.md") << "---\ntags: [bio]\n" + t.substr(4);
    vault.scan();
  }
  const int64_t seq = store.changes(0, 100000).back().seq;
  svc.delete_note(kern);
  CHECK(count(store.changes(seq), "note", "delete") == 1);
  json trash = svc.trash();
  CHECK(trash.size() == 1 && trash[0]["key"] == kern_uid && trash[0]["folder"] == "Bio");
  CHECK(svc.trash_item(kern_uid)["content"].get<std::string>().find("Erbgut") != std::string::npos);
  json back = svc.restore_trash({kern_uid});
  CHECK(back["failed"] == 0 && back["restored"].size() == 1 && svc.trash().empty());
  const int64_t again = back["restored"][0];
  CHECK(store.uid(again) == kern_uid && store.note_cards(again)[0].sched.due == due);
  CHECK(svc.get_exam(exam)["notes"].size() == 1);
  {
    std::ifstream in(dir / "vault/Bio/Kern.md");
    std::string t((std::istreambuf_iterator<char>(in)), {});
    CHECK(t.find("tags: [bio]") != std::string::npos);
    CHECK(!fs::exists(dir / "vault/.trash/Bio/Kern.md"));
  }

  // a folder goes and comes back as a whole; the log knows moves
  svc.rename_folder("Bio", "Uni");
  svc.delete_folder("Uni");
  CHECK(svc.trash().size() == 2 && svc.trash()[0]["batch_name"] == "Uni");
  auto log = store.changes(seq);
  CHECK(count(log, "folder", "move") == 1 && count(log, "folder", "delete") == 1);
  for (size_t i = 1; i < log.size(); i++) CHECK(log[i].seq > log[i - 1].seq);
  json keys = json::array();
  for (const auto& t : svc.trash()) keys.push_back(t["key"]);
  CHECK(svc.restore_trash(keys)["restored"].size() == 2);
  CHECK(fs::exists(dir / "vault/Uni/Zelle.md") && fs::exists(dir / "vault/Uni/Kern.md"));

  // a file moved out of .trash by hand is the same note again
  const int64_t kern2 = svc.find_note("Kern");
  svc.delete_note(kern2);
  svc.create_note_markdown("Ganz anders", "belegt die Nummer neu");
  fs::rename(dir / "vault/.trash/Uni/Kern.md", dir / "vault/Kern.md");
  vault.scan();
  CHECK(store.uid(svc.find_note("Kern")) == kern_uid && svc.trash().empty());
  CHECK(svc.find_note("Ganz anders") != 0);

  // board and calendar views survive Markdown and row changes from MCP; other apps see a table
  const std::string views = R"([{"id":"v1","name":"Board","type":"board","filters":[],"groupBy":"s"},{"id":"v2","name":"Kalender","type":"calendar","filters":[],"dateBy":"d"}])";
  json db = {{"type", "database"}, {"attrs", {{"id", "db"}, {"title", "Aufgaben"}, {"properties", json::parse(R"([{"id":"t","name":"Aufgabe","type":"title"},
    {"id":"s","name":"Status","type":"status","options":[{"id":"o","name":"Offen","color":"gray"}]},{"id":"d","name":"Fällig","type":"date"}])")},
    {"rows", json::parse(R"([{"id":"r","cells":{"t":"Lesen","s":"o","d":"2026-02-14"}}])")}, {"views", json::parse(views)}}}};
  const int64_t plan = svc.create_note("Plan", doc({db}).dump())["id"];
  svc.upsert_database_row(plan, "db", "r", {{"Status", "Fertig"}, {"Fällig", "2026-02-20"}});
  svc.update_note_markdown(plan, "Plan", text(plan));
  CHECK(json::parse(store.get(plan)->content)["content"][0]["attrs"]["views"] == json::parse(views));
  CHECK(text(plan).find("| Lesen | Fertig | 2026-02-20 |") != std::string::npos);
  json seen = svc.databases(plan)[0]["views"];
  CHECK(seen.size() == 2 && seen[0]["by"] == "Status" && seen[1]["by"] == "Fällig" && seen[1]["type"] == "calendar");

  // a block that another program broke does not keep the rest of the note from being read
  const std::string broken = R"(Text davor

<!-- synapse-db {"id":"b","title":7,"properties":[null,{"id":"t","type":"title"},{"id":"s","type":"select","options":[1]}],"rows":[3,{"id":"r","cells":{"t":5,"s":{"a":1}}},{"id":"q"}],"views":[{"id":"v","type":4}]} -->)";
  svc.update_note_markdown(plan, "Plan", broken);
  CHECK(text(plan).find("Text davor") != std::string::npos && svc.databases(plan)[0]["rows"].size() == 2);
  svc.update_note_markdown(plan, "Plan", "Text davor\n\n<!-- synapse-db [1] -->");
  CHECK(svc.databases(plan).empty() && text(plan).find("synapse-db [1]") != std::string::npos);  // no database at all: stays visible

  // only files that are in .trash can be named
  std::ofstream(dir / "vault/.trash/Alt.md") << "Von früher\n";
  std::ofstream(dir / "geheim.md") << "geheim\n";
  CHECK(svc.trash().size() == 1);
  for (const char* key : {"../geheim.md", ".trash/../../geheim.md", "Kern.md", "", "/etc/passwd"}) {
    CHECK(svc.restore_trash({key})["failed"] == 1);
    CHECK(svc.purge_trash({key}) == 0);
  }
  CHECK(svc.restore_trash({".trash/Alt.md"})["restored"].size() == 1);
  CHECK(text(svc.find_note("Alt")).find("Von früher") == 0);
  svc.delete_note(svc.find_note("Alt"));
  CHECK(svc.purge_trash("all") == 1 && svc.trash().empty() && !fs::exists(dir / "vault/.trash/Alt.md"));
  for (json bad : {json(), json("x"), json::array(), json::array({1}), json::object()}) {
    bool threw = false;
    try { svc.restore_trash(bad); } catch (const ServiceError&) { threw = true; }
    CHECK(threw);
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
    CHECK(pc.Get("/api/notes", httplib::Headers{{"Host", "evil.example"}})->status == 403);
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
    CHECK(phone.Get("/api/notes", httplib::Headers{{"Cookie", "synapse_session="}})->status == 401);
    CHECK(phone.Get("/api/notes", httplib::Headers{{"Host", "localhost"}, {"X-Forwarded-For", "127.0.0.1"}})->status == 401);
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
    // text recognition: reading a page yes, downloading, switching and removing it no
    CHECK(phone.Post("/api/ocr/download", me, "{}", J)->status == 403 && phone.Post("/api/ocr/cancel", me, "{}", J)->status == 403);
    CHECK(phone.Put("/api/ocr", me, R"({"auto":false})", J)->status == 403 && phone.Delete("/api/ocr", me)->status == 403);
    CHECK(json::parse(phone.Get("/api/ocr", me)->body)["manage"] == false && phone.Post("/api/ocr/page?name=x.pdf&page=1", me, "", J)->status == 404);
    CHECK(phone.Get("/api/ocr")->status == 401 && phone.Get("/api/pdf/highlights?pdf=x.pdf")->status == 401 && phone.Get("/api/pdf/highlights?pdf=x.pdf", me)->status == 404);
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
      slow.Post("/api/auth/pair", 10000, [&](size_t, size_t, httplib::DataSink& sink) {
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
    CHECK(c.Get("/api/notes", httplib::Headers{{"Host", "notes.example.com"}, *me.begin()})->status == 200);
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
    CHECK(c.Put("/api/access", me, R"({"password":"another one","current":"correct horse"})", J)->status == 200);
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

// Notes, imports and files that are broken or made to do harm. Most inputs were found with tests/fuzz.cpp.
static void test_hostile_input() {
  auto times = [](const char* s, int n) {
    std::string out;
    for (int i = 0; i < n; i++) out += s;
    return out;
  };
  // Every Markdown file has to become a document that can be stored, read and written again.
  std::string nested;
  for (int i = 0; i < 300; i++) nested += std::string(static_cast<size_t>(i) * 2, ' ') + "- level " + std::to_string(i) + "\n";
  const std::string deep = times("[", 100000) + times("]", 100000);
  const std::vector<std::string> files = {
      nested,
      times("- ", 20000) + "x",
      times("> - ", 20000) + "x",
      times("> [!toggle]- a\n> ", 50) + "x",
      times("*a **b ", 5000),
      times("[", 50000),
      times("![", 20000) + "](x)",
      "| a |\n|---|\n" + times("| b |\n", 2000),
      "<!-- synapse-db " + deep + " -->",
      "<!-- synapse-db {\"rows\":" + deep + "} -->",
      "<!-- synapse-db 5 -->\n\n| a |\n|---|\n| b |",
      R"(<!-- synapse-db {"properties":[1,"x"],"rows":{"a":[]}} -->)",
      "![a](attachments/x.png)\n\n<!-- synapse-occlusion " + deep + " -->",
      "![a](attachments/x.png)\n\n<!-- synapse-occlusion {\"x\":1} -->",
      "&#0; &#xD800; &#x110000; &#9999999; &#xFFFFFFF;",
      "> [!tip] A title\n> text",
      "```\n" + times("`", 50000),
  };
  for (const auto& f : files) {
    try {
      const auto start = std::chrono::steady_clock::now();
      const json d = json::parse(markdown_to_doc(f).dump());
      CHECK(!nested_deeper(d, 100));
      check_doc(d);
      check_doc(markdown_to_doc(doc_to_markdown(d)));
      CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));  // generous: also runs with sanitizers
    } catch (const std::exception& e) {
      std::cerr << "input " << f.substr(0, 40) << "…: " << e.what() << "\n";
      CHECK(false);
    }
  }
  // too deep lists lose their indentation, never their text
  const std::string all = plain_text(markdown_to_doc(nested));
  CHECK(all.find("level 0\n") != std::string::npos && all.find("level 299") != std::string::npos);
  CHECK(plain_text(markdown_to_doc("&#x1F600; &#xD800;")) == "\xF0\x9F\x98\x80 \xEF\xBF\xBD");
  // a callout with a title used to become a broken document
  const json callout = markdown_to_doc("> [!tip] A title\n> text")["content"][0];
  CHECK(callout["type"] == "callout" && callout["content"][0]["type"] == "paragraph" && callout["content"].size() == 2);

  // Attributes that are missing or of the wrong type: an error or a default, never the end of the program.
  for (const char* node : {R"({"type":"image"})", R"({"type":"image","attrs":{"occlusions":[{"x":1}]}})", R"({"type":"image","attrs":{"src":5,"alt":[]}})",
                           R"({"type":"orderedList","attrs":{"start":1e300},"content":[{"type":"listItem"}]})", R"({"type":"heading","attrs":{"level":-1e300}})",
                           R"({"type":"orderedList","attrs":{"start":2147483647},"content":[{"type":"listItem"},{"type":"listItem"}]})",
                           R"({"type":"database"})", R"({"type":"mermaid","attrs":{"code":7}})", R"({"type":5})", R"([1])", R"("x")"}) {
    try {
      check_doc(doc({json::parse(node)}));
    } catch (const json::exception&) {
    }
  }
}

// What browsers are told, on the usual port and on the one for paired devices.
static void test_headers() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-headers-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "public" / "assets");
  fs::create_directories(dir / "vault" / "attachments");
  std::ofstream(dir / "public" / "index.html") << "<html>";
  std::ofstream(dir / "public" / "assets" / "a.js") << "1";
  for (const char* f : {"x.png", "x.svg", "x.html", "x.js", "x.xml", "x.pdf", "x", "x.xhtml", "x.mp4"}) std::ofstream(dir / "vault" / "attachments" / f) << "x";
  ServerOptions o;
  o.port = 0;
  o.lan_port = 0;
  o.default_vault = dir / "vault";
  o.settings_file = dir / "settings.json";
  o.static_dir = (dir / "public").string();
  SynapseServer server(o);
  std::thread t([&] { server.run(); });
  const char* J = "application/json";
  httplib::Client pc("127.0.0.1", server.wait_until_ready());
  const int port = json::parse(pc.Put("/api/access", R"({"lan":true})", J)->body)["lan"]["port"];
  httplib::Client phone("127.0.0.1", port);
  const std::string code = json::parse(pc.Post("/api/access/pair", "{}", J)->body)["code"];
  // through a proxy that speaks HTTPS (Tailscale Serve, Caddy …) the cookie never travels unencrypted
  auto paired = phone.Post("/api/auth/pair", httplib::Headers{{"Host", "pc.tail1234.ts.net"}, {"Origin", "https://pc.tail1234.ts.net"}, {"X-Forwarded-Proto", "https"}},
                           json{{"code", code}}.dump(), J);
  CHECK(paired->status == 200);
  const std::string cookie = paired->get_header_value("Set-Cookie");
  CHECK(cookie.find("; Secure") != std::string::npos);
  const httplib::Headers me{{"Cookie", cookie.substr(0, cookie.find(';'))}};
  // claiming to come through HTTPS does not open anything
  CHECK(phone.Get("/api/notes", httplib::Headers{{"X-Forwarded-Proto", "https"}, {"X-Forwarded-For", "127.0.0.1"}, {"X-Forwarded-Host", "localhost"}, {"Tailscale-User-Login", "me@example.com"}})->status == 401);
  CHECK(phone.Post("/api/notes", httplib::Headers{{"Host", "pc.tail1234.ts.net"}, {"Origin", "https://other.ts.net"}, *me.begin()}, "{}", J)->status == 403);

  for (httplib::Client* c : {&pc, &phone}) {
    auto get = [&](const std::string& path) { return c->Get(path, me); };
    auto csp = [&](const std::string& path) { return get(path)->get_header_value("Content-Security-Policy"); };
    for (const char* p : {"/", "/assets/a.js", "/api/notes", "/uploads/x.png", "/nothing", "/api/notes/999"}) {
      auto r = get(p);
      CHECK(r->get_header_value_count("Content-Security-Policy") == 1);
      CHECK(r->get_header_value("Content-Security-Policy").find("frame-ancestors 'none'") != std::string::npos);
      CHECK(r->get_header_value("X-Content-Type-Options") == "nosniff");
      CHECK(r->get_header_value("X-Frame-Options") == "DENY");
      CHECK(r->get_header_value("Referrer-Policy") == "same-origin");
      CHECK(r->has_header("Permissions-Policy"));
    }
    const std::string page = csp("/");
    CHECK(page.find("'unsafe-eval'") == std::string::npos && page.find("script-src 'self' 'wasm-unsafe-eval';") != std::string::npos);
    CHECK(page.find(" https://api.github.com;") != std::string::npos);
    CHECK(get("/")->get_header_value("Cache-Control") == "no-cache");
    CHECK(get("/assets/a.js")->get_header_value("Cache-Control").find("immutable") != std::string::npos);
    for (const char* p : {"/api/notes", "/api/settings", "/api/auth/session", "/api/notes/999", "/assets/none.js"})
      CHECK(get(p)->get_header_value("Cache-Control") == "no-store");
    // files of the vault are data
    CHECK(get("/uploads/x.png")->get_header_value("Content-Type") == "image/png" && !get("/uploads/x.png")->has_header("Content-Disposition"));
    CHECK(get("/uploads/x.pdf")->get_header_value("Content-Type") == "application/pdf" && csp("/uploads/x.pdf").find("script-src 'none'") == 0);
    CHECK(get("/uploads/x.png")->get_header_value("Cache-Control") == "private, no-cache");
    for (const char* p : {"/uploads/x.svg", "/uploads/x.html", "/uploads/x.js", "/uploads/x.xml", "/uploads/x", "/uploads/x.xhtml"}) {
      auto r = get(p);
      CHECK(r->status == 200 && r->get_header_value("Content-Disposition") == "attachment");
      CHECK(r->get_header_value_count("Content-Type") == 1);
      CHECK(r->get_header_value("Content-Type") == (std::string(p) == "/uploads/x.svg" ? "image/svg+xml" : "application/octet-stream"));
      const std::string rules = r->get_header_value("Content-Security-Policy");
      CHECK(rules.find("default-src 'none'") == 0 && rules.find("sandbox") != std::string::npos);
    }
  }
  // strangers cannot make the server read large bodies
  CHECK(phone.Post("/api/auth/pair", std::string(100000, 'x'), J)->status == 413);
  // line breaks in a header value do not become headers of the answer
  auto split = pc.Get("/api/status", httplib::Headers{{"Origin", "http://localhost%0d%0aSet-Cookie: a=b"}});
  CHECK(!split || !split->has_header("Set-Cookie"));
  // broken documents through the real server
  CHECK(pc.Post("/api/notes", R"({"title":"x","content":{"type":"doc","content":[{"type":"image"}]}})", J)->status == 201);
  CHECK(pc.Post("/api/notes", R"({"title":"x","content":{"type":"doc","content":[[1]]}})", J)->status == 400);
  CHECK(pc.Post("/api/exams", R"({"name":"x","date":"99999999999-99-99"})", J)->status == 400);
  CHECK(pc.Post("/api/markdown", json{{"markdown", std::string(200000, '-') + " " + std::string(200000, '[')}}.dump(), J)->status == 200);
  CHECK(pc.Get("/api/status")->status == 200);
  server.stop();
  t.join();
  fs::remove_all(dir);
}

// Ratings and thoughts of a phone that had no connection for a while
static void test_update_signature() {
  using update_signature::check;
  // made with scripts/sign-release.html and a key that is used nowhere else
  const std::vector<std::string> keys = {"4aedcc9ce044513ef427adb6968948fc0c91e2ee8849de1b5116d0b049899d53"};
  const std::string text = R"(synapse-release 1
version 0.4.0
file 8ba56c7e78c98c2c1a13511aa8a9aceb0e1b73f714ca3c3c70da0d047e33017d Synapse-0.4.0-macos-arm64.dmg
file d9ccc60a51e076e53b8fe3c1e7d402ee7beee576653ae07161b650b301e77d4b Synapse-Setup-0.4.0-windows-x64.exe
file c81d9b9ed4bbecb8ceb28d09559a4e1401f53a07ee2b9cd22b612643b0e54bca synapse_0.4.0_amd64.deb
signature 727976014412ae29486708852aca5ba35f526019df3b2c704d9a998ae39cf77c3ca8fb9877bd8d2e577b0f3fdcf956b7f882371a9a51d238cfc0487d40314f0d
)";
  const std::string file = "Synapse-Setup-0.4.0-windows-x64.exe", sum = "d9ccc60a51e076e53b8fe3c1e7d402ee7beee576653ae07161b650b301e77d4b";
  CHECK(check(text, file, sum, "0.3.2", keys) == "" && check(text, file, sum, "0.3.2-91-gabcdef0", keys) == "");
  const std::string other(64, '1');
  CHECK((check(text, file, sum, "0.3.2", {other, keys[0]}) == ""));
  // somebody else's key, none, or nonsense
  CHECK((check(text, file, sum, "0.3.2", {other}) == "signature" && check(text, file, sum, "0.3.2", {}) == "signature" && check(text, file, sum, "0.3.2", {"", "xyz"}) == "signature"));
  // another file, or the checksum of another one
  CHECK(check(text, file, other, "0.3.2", keys) == "checksum" && check(text, "Synapse-Setup.exe", sum, "0.3.2", keys) == "checksum" && check(text, "synapse_0.4.0_amd64.deb", sum, "0.3.2", keys) == "checksum");
  // never back to an older version
  CHECK(check(text, file, sum, "0.4.0", keys) == "old" && check(text, file, sum, "0.10.0", keys) == "old" && check(text, file, sum, "1.0.0", keys) == "old");
  for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{{"version 0.4.0", "version 9.4.0"}, {"d9ccc6", "e9ccc6"}, {"signature 7", "signature 8"}, {"synapse-release 1", "synapse-release 2"}, {"file 8ba", "file " + other + " " + file + "\nfile 8ba"}}) {
    std::string t = text;
    CHECK(t.find(from) != std::string::npos);
    CHECK(check(t.replace(t.find(from), from.size(), to), file, sum, "0.3.2", keys) == "signature");
  }
  CHECK(check(text + "file " + other + " " + file + "\n", file, other, "0.3.2", keys) == "signature");
  for (const char* bad : {"", "signature ", "\nsignature ", "\nsignature zz", "synapse-release 1\nversion 1\n"}) CHECK(check(bad, file, sum, "0.3.2", keys) == "signature");
  for (const auto& k : update_signature::trusted_keys()) CHECK(k.size() == 64 && k.find_first_not_of("0123456789abcdef") == std::string::npos);
}

// The old Synapse is still closing while the new one starts
static void test_busy_database() {
  const auto file = std::filesystem::temp_directory_path() / ("synapse-busy-" + std::to_string(std::random_device{}()) + ".db");
  {
    Db first(file.string());
    first.exec("CREATE TABLE t (x); BEGIN EXCLUSIVE; INSERT INTO t VALUES (1);");
    std::thread closing([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      first.exec("COMMIT");
    });
    bool ok = true;
    try {
      Db second(file.string());
      second.exec("INSERT INTO t VALUES (2);");
    } catch (const DbError&) {
      ok = false;
    }
    closing.join();
    CHECK(ok);
  }
  for (const char* end : {"", "-wal", "-shm"}) std::filesystem::remove(file.string() + end);
}

static void test_backups() {
  namespace fs = std::filesystem;
  // which ones stay
  const int64_t day = Backups::kEvery, base = 20'000 * day;
  std::vector<int64_t> many;
  for (int i = 0; i < 60; i++) many.push_back(base - i * day);
  many.insert(many.begin(), {base + 3000, base + 2000, base + 1000});
  const auto keep = Backups::keep(many);
  CHECK(keep[0] && keep[1] && !keep[2] && !keep[3] && keep[4] && keep[9] && !keep[62] && std::count(keep.begin(), keep.end(), true) >= 10 && std::count(keep.begin(), keep.end(), true) <= 13);
  CHECK(Backups::keep({}).empty());
  CHECK(Backups::due({}, base) && Backups::due({base - day}, base) && !Backups::due({base - day + 1}, base));
  CHECK(Backups::due({base + 900 * day, base - 2 * day}, base));  // made while the clock was wrong

  const fs::path dir = fs::temp_directory_path() / ("synapse-backups-" + std::to_string(getpid()));
  fs::remove_all(dir);
  const fs::path vault = dir / "vault", db = vault / ".synapse" / "synapse.db";
  fs::create_directories(vault);
  const char* J = "application/json";
  // One run of Synapse; `work` gets a client.
  auto run = [&](const std::function<void(httplib::Client&)>& work) {
    ServerOptions o;
    o.port = 0;
    o.lan_port = 0;
    o.default_vault = vault;
    o.settings_file = dir / "config" / "settings.json";
    SynapseServer server(o);
    std::thread t([&] { server.run(); });
    httplib::Client c("127.0.0.1", server.wait_until_ready());
    work(c);
    server.stop();
    t.join();
  };
  auto get = [](httplib::Client& c, const std::string& path) { return json::parse(c.Get(path)->body); };
  auto reps = [&](httplib::Client& c) {
    std::map<std::string, int> out;
    for (const auto& n : get(c, "/api/notes"))
      for (const auto& card : get(c, "/api/notes/" + std::to_string(n["id"].get<int64_t>()) + "/cards")) out[card["front"]] = card["reps"];
    return out;
  };
  auto rate = [&](httplib::Client& c, const std::string& front) {
    for (const auto& card : get(c, "/api/review/queue"))
      if (card["front"] == front) CHECK(c.Post("/api/cards/" + std::to_string(card["id"].get<int64_t>()) + "/review", R"({"rating":4})", J)->status == 200);
  };
  auto spit = [](const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary | std::ios::trunc) << text; };
  auto slurp = [](const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  std::string id;

  run([&](httplib::Client& c) {
    for (const char* n : {"A", "B", "C"})
      CHECK(c.Post("/api/notes", json{{"title", n}, {"markdown", std::string("Frage ") + n + " >> Antwort"}}.dump(), J)->status == 201);
    rate(c, "Frage A");
    CHECK(get(c, "/api/backups")["items"].empty() && get(c, "/api/backups")["recovered"].is_null());
    const json made = json::parse(c.Post("/api/backups", "{}", J)->body);
    CHECK(made["items"].size() == 1 && made["items"][0]["bytes"].get<int64_t>() > 1000);
    id = made["items"][0]["id"];
    // after the copy: more is learned, a note changes, one goes, one is new
    rate(c, "Frage B");
    std::map<std::string, int64_t> ids;
    for (const auto& n : get(c, "/api/notes")) ids[n["title"]] = n["id"];
    CHECK(c.Put("/api/notes/" + std::to_string(ids["B"]), json{{"markdown", "Frage B >> Antwort\n\nspaeter geschrieben"}}.dump(), J)->status == 200);
    CHECK(c.Delete("/api/notes/" + std::to_string(ids["C"]))->status == 204);
    CHECK(c.Post("/api/notes", json{{"title", "D"}, {"markdown", "Frage D >> Antwort"}}.dump(), J)->status == 201);
    CHECK(c.Post("/api/notes", json{{"title", "E"}, {"markdown", "Frage E >> Antwort"}}.dump(), J)->status == 201);
    for (const char* bad : {R"({"id":"1"})", R"({"id":"../.."})", R"({"id":5})", "{}", R"({"id":"99999999999999999999"})"}) CHECK(c.Post("/api/backups/restore", bad, J)->status == 404);
  });
  const std::string b_now = slurp(vault / "B.md");

  // Everything that was written is still there, what was learned is as it was at the time of the copy.
  auto as_before = [&](httplib::Client& c) {
    for (int i = 0; i < 100 && get(c, "/api/notes").size() != 4; i++) std::this_thread::sleep_for(std::chrono::milliseconds(200));  // C goes after a few scans
    std::set<std::string> titles;
    for (const auto& n : get(c, "/api/notes")) titles.insert(n["title"].get<std::string>());
    CHECK((titles == std::set<std::string>({"A", "B", "D", "E"})));
    CHECK((reps(c) == std::map<std::string, int>({{"Frage A", 1}, {"Frage B", 0}, {"Frage D", 0}, {"Frage E", 0}})));
    CHECK(slurp(vault / "B.md") == b_now && !fs::exists(vault / "C.md"));
    for (const char* n : {"D", "E"}) CHECK(slurp(vault / (std::string(n) + ".md")).find(std::string("Frage ") + n) != std::string::npos);
    size_t files = 0;
    for (const auto& f : fs::directory_iterator(vault)) files += f.path().extension() == ".md";
    CHECK(files == 4);
  };

  // a damaged database
  {
    std::string broken = slurp(db);
    CHECK(broken.size() > 20'000);
    for (size_t i = 5000; i < broken.size(); i++) broken[i] = static_cast<char>(i * 7);
    spit(db, broken);
  }
  run([&](httplib::Client& c) {
    CHECK(get(c, "/api/backups")["recovered"]["from"].get<int64_t>() == std::stoll(id));
    as_before(c);
    rate(c, "Frage D");
  });
  size_t aside = 0;
  for (const auto& f : fs::directory_iterator(db.parent_path())) aside += f.path().filename().string().find("damaged") != std::string::npos;
  CHECK(aside >= 1);

  // it is gone altogether; without notes it is taken for a new folder
  fs::remove(db);
  run([&](httplib::Client& c) { as_before(c); });

  // going back by hand restarts the server; the state before that is a copy, too
  run([&](httplib::Client& c) {
    rate(c, "Frage B");
    CHECK(reps(c)["Frage B"] == 1);
    CHECK(c.Post("/api/backups/restore", json{{"id", id}}.dump(), J)->status == 200);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    for (int i = 0; i < 100 && !c.Get("/api/status"); i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    as_before(c);
    const json items = get(c, "/api/backups")["items"];
    CHECK(items.size() == 2 && items[1]["id"] == id);
    CHECK(c.Post("/api/backups/restore", json{{"id", items[0]["id"]}}.dump(), J)->status == 200);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    for (int i = 0; i < 100 && !c.Get("/api/status"); i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(reps(c)["Frage B"] == 1);
  });
  fs::remove(db);
  for (const char* n : {"A.md", "B.md", "D.md", "E.md"}) fs::remove(vault / n);
  run([&](httplib::Client& c) { CHECK(get(c, "/api/notes").empty()); });

  // a copy from a time that has not come yet is not the newest one
  {
    { NoteStore store((dir / "clock.db").string()); }
    Backups b(dir / "config", dir / "clock.db", vault);
    b.make();
    const std::string first = b.list()["items"][0]["id"];
    for (const auto& d : fs::directory_iterator(dir / "config" / "backups"))
      if (fs::exists(d.path() / first)) fs::rename(d.path() / first, d.path() / "2500000000000");
    b.make();
    const json items = b.list()["items"];
    CHECK(items.size() == 2 && items[0]["at"].get<int64_t>() <= now_ms() && items[1]["id"] == "2500000000000");
  }

  // no copy: nothing is touched, as before
  CHECK(Backups(dir / "elsewhere", dir / "none.db", vault).restore("123") == false);
  fs::remove_all(dir);
}

static void test_app_files_and_progress() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-app-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "static" / "assets" / "deep");
  auto spit = [](const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; };
  spit(dir / "static" / "index.html", "page");
  spit(dir / "static" / "assets" / "a.js", "plain");
  spit(dir / "static" / "assets" / "a.js.gz", "packed");
  spit(dir / "static" / "assets" / "b.js", "only plain");
  spit(dir / "static" / "assets" / "deep" / "c.js.gz", "packed");
  spit(dir / "static" / "secret.js.gz", "packed");
  ServerOptions o;
  o.port = 0;
  o.lan_port = 0;
  o.default_vault = dir / "vault";
  o.settings_file = dir / "config" / "settings.json";
  o.static_dir = (dir / "static").string();
  o.allowed_hosts = "192.168.0.5";
  fs::create_directories(o.default_vault);
  SynapseServer server(o);
  std::thread t([&] { server.run(); });
  httplib::Client c("127.0.0.1", server.wait_until_ready());
  const char* J = "application/json";

  // a compressed copy only for browsers that can read it, and only where there is one
  const httplib::Headers gz = {{"Accept-Encoding", "gzip, deflate, br"}};
  c.set_decompress(false);
  auto r = c.Get("/assets/a.js", gz);
  CHECK(r && r->status == 200 && r->body == "packed" && r->get_header_value("Content-Encoding") == "gzip" && r->get_header_value("Content-Type") == "text/javascript" && r->get_header_value("Vary") == "Accept-Encoding");
  CHECK(r->get_header_value("Cache-Control").find("immutable") != std::string::npos && r->has_header("Content-Security-Policy") && r->get_header_value("X-Content-Type-Options") == "nosniff");
  r = c.Get("/assets/a.js", httplib::Headers{{"Accept-Encoding", "identity"}});
  CHECK(r && r->body == "plain" && !r->has_header("Content-Encoding"));
  r = c.Get("/assets/b.js", gz);
  CHECK(r && r->body == "only plain" && !r->has_header("Content-Encoding"));
  for (const char* p : {"/assets/../secret.js", "/assets/..%2Fsecret.js", "/assets/deep/c.js", "/assets/none.js"}) {
    r = c.Get(p, gz);
    CHECK(r && r->body != "packed");
  }

  // the list of notes is only sent again when it changed
  r = c.Get("/api/tree");
  const std::string tag = r->get_header_value("ETag");
  CHECK(tag.size() == 34);
  r = c.Get("/api/tree", httplib::Headers{{"If-None-Match", tag}});
  CHECK(r && r->status == 304 && r->body.empty());
  CHECK(c.Post("/api/notes", R"({"title":"A","markdown":"Eins >> 1\n\nZwei :: 2\n\nDrei >> 3"})", J)->status == 201);
  r = c.Get("/api/tree", httplib::Headers{{"If-None-Match", tag}});
  CHECK(r && r->status == 200 && r->get_header_value("ETag") != tag && json::parse(r->body)["notes"].size() == 1);

  // the number that windows ask for all few seconds
  auto state = [&] { return json::parse(c.Get("/api/state")->body)["state"].get<std::string>(); };
  auto later = [&](const std::string& old) {  // folders are looked through every two seconds
    for (int i = 0; i < 100 && state() == old; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return state() != old;
  };
  std::this_thread::sleep_for(std::chrono::milliseconds(2500));  // the new note's folder was looked at
  std::string old = state();
  c.Get("/api/tree"), c.Get("/api/exams"), c.Get("/api/review/stats");
  CHECK(state() == old);  // looking changes nothing
  CHECK(c.Post("/api/notes", R"({"title":"B"})", J)->status == 201 && state() != old);
  old = state();
  fs::create_directories(dir / "vault" / "Neu");
  CHECK(later(old));
  old = state();
  spit(dir / "vault" / "Neu" / "x.canvas", "{}");
  CHECK(later(old));
  old = state();
  spit(dir / "vault" / "Neu" / "y.md", "anderswo");
  CHECK(later(old));
  for (const auto& n : json::parse(c.Get("/api/notes")->body))
    if (n["title"] != "A") CHECK(c.Delete("/api/notes/" + std::to_string(n["id"].get<int64_t>()))->status < 300);

  // compressed only on the way to other devices, and never what is about access
  const httplib::Headers near = {{"Accept-Encoding", "gzip"}}, plain = {{"Host", "192.168.0.5"}};
  httplib::Headers far = plain;
  far.emplace("Accept-Encoding", "gzip");
  CHECK(c.Post("/api/notes", json{{"title", "Long"}, {"markdown", std::string(5000, 'x')}}.dump(), J)->status == 201);
  int64_t big = 0;
  for (const auto& n : json::parse(c.Get("/api/notes")->body)) if (n["title"] == "Long") big = n["id"];
  const std::string where = "/api/notes/" + std::to_string(big);
  const std::string whole = c.Get(where, near)->body;
  CHECK(json::parse(whole)["title"] == "Long" && c.Get(where, plain)->body == whole);
  r = c.Get(where, far);
  CHECK(r && r->get_header_value("Content-Encoding") == "gzip" && r->get_header_value("Vary") == "Accept-Encoding" && r->body.size() < whole.size() / 5 && r->has_header("Content-Security-Policy"));
  size_t size = 0;
  void* raw = r->body.size() > 18 ? tinfl_decompress_mem_to_heap(r->body.data() + 10, r->body.size() - 18, &size, 0) : nullptr;
  CHECK(raw && std::string(static_cast<char*>(raw), size) == whole);
  mz_free(raw);
  // checksum and length at the end, lowest byte first
  uint64_t end = 0;
  for (size_t i = 0; i < 8; i++) end |= static_cast<uint64_t>(static_cast<unsigned char>(r->body[r->body.size() - 8 + i])) << (8 * i);
  CHECK(end == (static_cast<uint64_t>(whole.size()) << 32 | mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(whole.data()), whole.size())));
  CHECK(!c.Get("/api/access", far)->has_header("Content-Encoding"));
  CHECK(c.Delete(where)->status < 300);

  // cards go on where they were in the other app
  const int64_t note = json::parse(c.Get("/api/notes")->body)[0]["id"], now = now_ms(), day = 86'400'000;
  auto cards = [&] { return json::parse(c.Get("/api/notes/" + std::to_string(note) + "/cards")->body); };
  const json before = cards();
  CHECK(before.size() == 4);
  auto progress = [&](const json& id, double stability, int64_t due) {
    return json{{"id", id}, {"state", 2}, {"stability", stability}, {"difficulty", 5.5}, {"due", due}, {"last_review", now - 10 * day}, {"reps", 7}, {"lapses", 1}};
  };
  auto send = [&](const json& list) { return c.Post("/api/cards/progress", json{{"cards", list}}.dump(), J); };
  CHECK(c.Post("/api/cards/" + std::to_string(before[3]["id"].get<int64_t>()) + "/review", R"({"rating":3})", J)->status == 200);
  r = send({progress(before[0]["id"], 40, now + 30 * day), progress(before[1]["id"], 1e12, now - day), progress(before[3]["id"], 99, now), progress(987654, 5, now)});
  CHECK(r->status == 200 && json::parse(r->body)["updated"] == 2);
  const json after = cards();
  CHECK(after[0]["state"] == 2 && after[0]["stability"] == 40.0 && after[0]["reps"] == 7 && after[0]["lapses"] == 1 && after[0]["due"] == now + 30 * day);
  CHECK(after[1]["stability"] == 36500.0 && after[2]["state"] == 0 && after[3]["reps"] == 1);
  // only what was not learned here yet
  CHECK(json::parse(send(json::array({progress(before[0]["id"], 1, now)}))->body)["updated"] == 0 && cards()[0]["stability"] == 40.0);
  // due today: the one from yesterday, and it can be rated as usual
  const json queue = json::parse(c.Get("/api/review/queue")->body);
  CHECK(std::any_of(queue.begin(), queue.end(), [&](const json& q) { return q["id"] == before[1]["id"]; }) && std::none_of(queue.begin(), queue.end(), [&](const json& q) { return q["id"] == before[0]["id"]; }));
  CHECK(c.Post("/api/cards/" + std::to_string(before[1]["id"].get<int64_t>()) + "/review", R"({"rating":3})", J)->status == 200);
  // nonsense is refused as a whole
  json bad = progress(before[2]["id"], 3, now);
  for (const auto& [key, value] : std::vector<std::pair<const char*, json>>{{"state", "2"}, {"stability", nullptr}, {"id", json::array()}, {"due", "x"}}) {
    json one = bad;
    one[key] = value;
    CHECK(send({bad, one})->status == 400);
  }
  CHECK(cards()[2]["state"] == 0);
  CHECK(send(json(2001, bad))->status == 400 && c.Post("/api/cards/progress", "[]", J)->status == 400 && c.Post("/api/cards/progress", "{}", J)->status == 400 && send({1})->status == 400);
  server.stop();
  t.join();
  fs::remove_all(dir);
}

static void test_ai_problems() {
  auto kind = [](long status, const char* body, const char* provider = "openai") { return ai::problem_kind(provider, status, body); };
  CHECK(kind(429, R"({"error":{"message":"You exceeded your current quota, please check your plan and billing details.","code":"insufficient_quota"}})") == "credit");
  CHECK(kind(400, R"({"error":{"message":"Your credit balance is too low to access the Anthropic API."}})", "anthropic") == "credit");
  CHECK(kind(402, "{}", "openrouter") == "credit" && kind(0, "Insufficient credits", "openrouter") == "credit");
  CHECK(kind(429, R"([{"error":{"message":"You exceeded your current quota, please check your plan and billing details."}}])", "gemini") == "limit");
  CHECK(kind(429, "Rate limit reached") == "limit" && kind(401, "x") == "key" && kind(400, "API key not valid", "gemini") == "key");
  CHECK(kind(404, "The model `x` does not exist") == "model" && kind(529, "Overloaded") == "busy" && kind(0, "Overloaded") == "busy");
  CHECK(kind(400, "This model's maximum context length is 8192 tokens") == "long" && kind(400, "something else") == "other");
  CHECK(ai::chat({"custom", "http://127.0.0.1:9", "m", ""}, {"", json::array(), 64}, [](const std::string&) { return true; }).kind == "offline");

  // every provider keeps its own key
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-ai-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "vault");
  httplib::Server provider;
  std::string seen;
  provider.Post("/v1/chat/completions", [&](const httplib::Request& q, httplib::Response& a) {
    seen = q.get_header_value("Authorization");
    a.status = 402;
    a.set_content(R"({"error":{"message":"no money"}})", "application/json");
  });
  const int port = provider.bind_to_any_port("127.0.0.1");
  std::thread pt([&] { provider.listen_after_bind(); });
  const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/v1";
  ServerOptions o;
  o.port = 0;
  o.lan_port = 0;
  o.default_vault = dir / "vault";
  o.settings_file = dir / "config" / "settings.json";
  SynapseServer server(o);
  std::thread t([&] { server.run(); });
  httplib::Client c("127.0.0.1", server.wait_until_ready());
  auto put = [&](const json& a) { auto r = c.Put("/api/settings", json{{"ai", a}}.dump(), "application/json"); CHECK(r && r->status == 200); return json::parse(r->body)["ai"]; };
  auto ask = [&] { seen.clear(); return json::parse(c.Post("/api/ai/chat", R"({"messages":[{"role":"user","content":"x"}]})", "application/json")->body); };
  json a = put({{"provider", "custom"}, {"base_url", url}, {"model", "m1"}, {"key", "first-key-1111"}});
  CHECK(a["has_key"] == true && a["saved"].empty() && a["key_hint"] == "1111");
  CHECK(ask()["kind"] == "credit" && seen == "Bearer first-key-1111");
  a = put({{"provider", "openai"}, {"base_url", url}, {"model", ""}, {"key", ""}});
  CHECK(a["has_key"] == false && a["key_hint"] == "" && a["saved"].size() == 1 && a["saved"][0]["provider"] == "custom");
  ask();
  CHECK(seen.empty());  // the key of the other provider does not go out
  a = put({{"key", "second-key-2222"}});
  CHECK(a["has_key"] == true && a["base_url"] == url);
  a = put({{"provider", "custom"}});  // one click
  CHECK(a["has_key"] == true && a["key_hint"] == "1111" && a["model"] == "m1" && a["base_url"] == url && a["saved"].size() == 1 && a["saved"][0]["provider"] == "openai");
  ask();
  CHECK(seen == "Bearer first-key-1111");
  std::ifstream in(o.settings_file);
  const std::string file((std::istreambuf_iterator<char>(in)), {});
  CHECK(file.find("first-key") == std::string::npos && file.find("second-key") == std::string::npos);
  CHECK(c.Get("/api/settings")->body.find("second-key") == std::string::npos);
  a = put({{"clear_key", true}});
  CHECK(a["has_key"] == false && a["saved"].size() == 1);
  a = put(nullptr);  // off: nothing is kept
  CHECK(a["provider"] == "" && a["saved"].empty());
  server.stop();
  t.join();
  provider.stop();
  pt.join();
  fs::remove_all(dir);
}

// A key belongs to the address it was entered for, and is in no answer.
static void test_ai_key_stays_with_its_address() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-aikey-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "vault");
  struct Provider {
    httplib::Server srv;
    std::string seen, url;
    std::thread t;
    Provider() {
      srv.Post(R"(/.*/chat/completions)", [this](const httplib::Request& q, httplib::Response& a) {
        seen = q.get_header_value("Authorization");
        a.status = 401;
        a.set_content(json{{"error", {{"message", "bad key: " + seen}}}}.dump(), "application/json");
      });
      url = "http://127.0.0.1:" + std::to_string(srv.bind_to_any_port("127.0.0.1"));
      t = std::thread([this] { srv.listen_after_bind(); });
    }
    ~Provider() { srv.stop(), t.join(); }
  } mine, other;
  ServerOptions o;
  o.port = 0;
  o.lan_port = 0;
  o.default_vault = dir / "vault";
  o.settings_file = dir / "config" / "settings.json";
  SynapseServer server(o);
  std::thread t([&] { server.run(); });
  httplib::Client c("127.0.0.1", server.wait_until_ready());
  auto put = [&](const json& a) { return json::parse(c.Put("/api/settings", json{{"ai", a}}.dump(), "application/json")->body)["ai"]; };
  auto ask = [&] { mine.seen.clear(), other.seen.clear(); return c.Post("/api/ai/chat", R"({"messages":[{"role":"user","content":"x"}]})", "application/json")->body; };
  put({{"provider", "custom"}, {"base_url", mine.url + "/v1"}, {"model", "m"}, {"key", "top-secret-1111"}});
  // a provider that repeats the key does not bring it to a paired device or into a log
  CHECK(ask().find("top-secret") == std::string::npos && mine.seen == "Bearer top-secret-1111");
  // the same server under another path is still the same server
  CHECK(put({{"base_url", mine.url + "/v2/"}})["has_key"] == true);
  ask();
  CHECK(mine.seen == "Bearer top-secret-1111");
  // changing over and coming back with another address
  put({{"provider", "ollama"}});
  json a = put({{"provider", "custom"}, {"base_url", other.url + "/v1"}});
  ask();
  CHECK(other.seen.empty() && a["has_key"] == false);
  put({{"provider", "custom"}, {"base_url", mine.url + "/v1"}, {"key", "top-secret-1111"}});
  a = put({{"base_url", other.url + "/v1"}});
  ask();
  CHECK(other.seen.empty() && a["has_key"] == false && a["key_hint"] == "");
  // the usual address of a provider is one as well
  put({{"provider", "openai"}, {"base_url", ""}, {"key", "top-secret-2222"}});
  CHECK(put({{"base_url", "https://api.openai.com/v1/"}})["has_key"] == true && put({{"base_url", other.url}})["has_key"] == false);
  // with a new key the new address is fine
  CHECK(put({{"base_url", mine.url + "/v1"}, {"key", "top-secret-3333"}})["has_key"] == true);
  server.stop();
  t.join();
  fs::remove_all(dir);
}

#if !defined(_WIN32)
// A full disk: what was there before stays, and nobody is told that it was saved.
static void test_full_disk() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-full-" + std::to_string(getpid()));
  fs::remove_all(dir);
  {
    NoteStore store(":memory:");
    SemanticIndex semantic(store, nullptr);
    Vault vault(store, dir, [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);
    const int64_t id = svc.create_note_markdown("Lang", "kurz", "")["id"];
    auto slurp = [](const fs::path& p) {
      std::ifstream in(p, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const std::string before = slurp(dir / "Lang.md");
    CHECK(before.find("kurz") != std::string::npos);
    rlimit old{};
    getrlimit(RLIMIT_FSIZE, &old);
    auto* handler = std::signal(SIGXFSZ, SIG_IGN);
    const rlimit small{20'000, old.rlim_max};
    setrlimit(RLIMIT_FSIZE, &small);
    auto refused = [](const std::function<void()>& f) {
      try {
        f();
      } catch (const std::exception&) {
        return true;
      }
      return false;
    };
    const bool note = refused([&] { svc.update_note_markdown(id, "Lang", std::string(100'000, 'x')); });
    const bool upload = refused([&] { svc.save_upload("x.png", std::string(100'000, 'x')); });
    setrlimit(RLIMIT_FSIZE, &old);
    std::signal(SIGXFSZ, handler);
    CHECK(note && upload);
    CHECK(slurp(dir / "Lang.md") == before);
    size_t files = 0;
    for (const auto& f : fs::recursive_directory_iterator(dir)) files += f.is_regular_file();
    CHECK(files == 1);  // no halves
    svc.update_note_markdown(id, "Lang", std::string(100'000, 'x'));
    CHECK(fs::file_size(dir / "Lang.md") > 100'000);
  }
  fs::remove_all(dir);
}
#endif

// A folder nobody may open ("lost+found") neither stops the others nor counts as empty.
static void test_closed_folder() {
#if defined(__linux__)
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-closed-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "zu");
  std::ofstream(dir / "zu" / "innen.md") << "innen";
  std::ofstream(dir / "offen.md") << "offen";
  {
    NoteStore store(":memory:");
    Vault vault(store, dir, [](int64_t) {}, [](int64_t) {});
    vault.scan();
    CHECK(store.list().size() == 2);
    // root may open everything, so the tests are somebody else for a moment
    fs::permissions(dir / "zu", fs::perms::none);
    const bool root = geteuid() == 0;
    if (root) CHECK(seteuid(65534) == 0);
    std::error_code ec;
    if (fs::directory_iterator(dir, ec); !ec) {  // the folder for temporary files may be closed to others, too
      CHECK(vault.folders() == std::vector<std::string>({"zu"}));
      for (int i = 0; i < 10; i++) vault.scan();
      CHECK(store.list().size() == 2);
    }
    if (root) CHECK(seteuid(0) == 0);
    fs::permissions(dir / "zu", fs::perms::owner_all);
  }
  fs::remove_all(dir);
#endif
}

// Many files are written to the database together; one that fails must not take the others with it.
static void test_bulk_import() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-bulk-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "vault" / "Ordner");
  for (int i = 0; i < 450; i++) std::ofstream(dir / "vault" / "Ordner" / ("N" + std::to_string(i) + ".md")) << "Frage " << i << " >> Antwort";
  const size_t all = 450;
  {
    NoteStore store((dir / "a.db").string());
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    vault.start();
    CHECK(store.list().size() == all);
  }
  NoteStore store((dir / "a.db").string());  // everything is really in the file
  CHECK(store.list().size() == all);
  Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
  const int64_t before = store.changes();
  for (int i = 0; i < 6; i++) vault.scan();
  CHECK(store.changes() == before && store.list().size() == all);  // nothing new
  {
    NoteStore::Bulk bulk(store);
    store.create("Kept", "");
    const int64_t n = store.list().size();
    CHECK(store.update(987654, "none", "") == std::nullopt && static_cast<int64_t>(store.list().size()) == n);
  }
  CHECK(NoteStore((dir / "a.db").string()).list().size() == all + 1);

  Db db(":memory:");
  db.exec("CREATE TABLE t(x)");
  {
    Tx outer(db);
    db.exec("INSERT INTO t VALUES (1)");
    { Tx lost(db); db.exec("INSERT INTO t VALUES (2)"); }
    { Tx kept(db); db.exec("INSERT INTO t VALUES (3)"); kept.commit(); }
    outer.commit();
  }
  Stmt sum(db, "SELECT sum(x) FROM t");
  CHECK(sum.step() && sum.col_int(0) == 4);
  fs::remove_all(dir);
}

// A window that still shows a deleted note must not write into the next new one.
static void test_ids_are_not_given_twice() {
  NoteStore store(":memory:");
  store.create("A", "");
  const int64_t gone = store.create("B", "").id;
  store.remove(gone);
  CHECK(store.create("C", "").id > gone);
}

static void test_offline() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-offline-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "vault");
  ServerOptions o;
  o.port = 0;
  o.lan_port = 0;
  o.default_vault = dir / "vault";
  o.settings_file = dir / "settings.json";
  SynapseServer server(o);
  std::thread t([&] { server.run(); });
  const char* J = "application/json";
  httplib::Client pc("127.0.0.1", server.wait_until_ready());
  const int port = json::parse(pc.Put("/api/access", R"({"lan":true})", J)->body)["lan"]["port"];
  httplib::Client phone("127.0.0.1", port);
  // nothing without pairing, everything with it
  CHECK(phone.Get("/api/offline/pack")->status == 401 && phone.Post("/api/offline/deliver", "{}", J)->status == 401 && phone.Post("/api/offline/notes", "{}", J)->status == 401);
  const std::string code = json::parse(pc.Post("/api/access/pair", "{}", J)->body)["code"];
  const std::string cookie = phone.Post("/api/auth/pair", json{{"code", code}}.dump(), J)->get_header_value("Set-Cookie");
  phone.set_default_headers({{"Cookie", cookie.substr(0, cookie.find(';'))}});

  auto make = [&](const std::string& title, const std::string& markdown) {
    return json::parse(pc.Post("/api/notes", json{{"title", title}, {"markdown", markdown}}.dump(), J)->body)["id"].get<int64_t>();
  };
  const int64_t bio = make("Bio", "Eins >> 1\n\nZwei >> 2\n\nDrei >> 3\n\nVier >> 4");
  make("Leer", "kein Text");
  auto pack = [&] { return json::parse(phone.Get("/api/offline/pack")->body); };
  auto cards = [&] {
    std::map<std::string, json> out;
    for (const auto& c : json::parse(pc.Get("/api/notes/" + std::to_string(bio) + "/cards")->body)) out[c["front"]] = c;
    return out;
  };
  const json p = pack();
  const std::string vault = p["vault"];
  CHECK(is_uid(vault) && p["cards"].size() == 4 && p["new_today"] == 4 && p["notes"].size() == 2 && p["notes"][0]["id"] == bio);
  CHECK(p["cards"][0]["then"].size() == 3 && p["cards"][0]["intervals"].size() == 4);
  CHECK(phone.Get("/api/offline/pack")->body.find("\"key\"") == std::string::npos);
  std::map<std::string, std::string> ref;
  for (const auto& c : p["cards"]) ref[c["front"]] = c["ref"];
  CHECK(json::parse(pc.Get("/api/review/queue")->body)[0]["ref"] == p["cards"][0]["ref"]);
  const json texts = json::parse(phone.Post("/api/offline/notes", json{{"ids", {bio, 9999}}}.dump(), J)->body);
  CHECK(texts.size() == 1 && texts[0]["content"].get<std::string>().find("Eins") != std::string::npos);

  auto send = [&](const json& reviews, const json& thoughts = json::array()) {
    auto r = phone.Post("/api/offline/deliver", json{{"vault", vault}, {"reviews", reviews}, {"thoughts", thoughts}}.dump(), J);
    CHECK(r && r->status == 200);
    return json::parse(r->body);
  };
  auto given = [&](const char* front, int64_t at, int rating) { return json{{"ref", ref[front]}, {"at", at}, {"rating", rating}}; };
  // what FSRS makes of these ratings
  auto same = [&](const char* front, const std::vector<std::pair<int64_t, int>>& log) {
    fsrs::CardState s;
    for (const auto& [at, r] : log) s = fsrs::review(s, static_cast<fsrs::Rating>(r), at);
    const json c = cards()[front];
    return c["reps"] == s.reps && c["due"] == s.due && c["state"] == static_cast<int>(s.state) && std::abs(c["stability"].get<double>() - s.stability) < 1e-9;
  };
  const int64_t now = now_ms(), hour = 3'600'000, day = 24 * hour;

  // the times count, not when it arrives, and the order within the message does not matter
  const json first = {given("Eins", now - 2 * day + 600'000, 3), given("Eins", now - 2 * day, 3), given("Zwei", now - day, 1)};
  CHECK(send(first)["reviews"] == json({"ok", "ok", "ok"}));
  CHECK(same("Eins", {{now - 2 * day, 3}, {now - 2 * day + 600'000, 3}}) && same("Zwei", {{now - day, 1}}));
  // the answer got lost: once more, alone and together with new ones
  CHECK(send(first)["reviews"] == json({"ok", "ok", "ok"}) && cards()["Eins"]["reps"] == 2);
  CHECK(send({first[0], first[0], given("Eins", now - hour, 4)})["reviews"] == json({"ok", "ok", "ok"}));
  CHECK(same("Eins", {{now - 2 * day, 3}, {now - 2 * day + 600'000, 3}, {now - hour, 4}}));

  // the same card was learned at the computer meanwhile; the phone was earlier
  const json there = json::parse(pc.Post("/api/cards/" + std::to_string(cards()["Drei"]["id"].get<int64_t>()) + "/review", R"({"rating":3})", J)->body);
  CHECK(send({given("Drei", now - hour, 1), given("Drei", now - hour + 60'000, 3)})["reviews"] == json({"ok", "ok"}));
  const json both = cards()["Drei"];
  CHECK(there["reps"] == 1 && both["reps"] == 3 && both["due"].get<int64_t>() > now + hour);
  {
    // … to the last digit what it would be if all of it had happened here
    fsrs::CardState s;
    for (const auto& [at, r] : std::vector<std::pair<int64_t, int>>{{now - hour, 1}, {now - hour + 60'000, 3}}) s = fsrs::review(s, static_cast<fsrs::Rating>(r), at);
    const int64_t at_pc = there["due"].get<int64_t>() - 600'000;  // a new card rated "good" comes back after 10 minutes
    s = fsrs::review(s, fsrs::Good, at_pc);
    CHECK(both["due"] == s.due && std::abs(both["stability"].get<double>() - s.stability) < 1e-9);
  }

  // the question is gone and comes back: so does what was learned, but nothing for cards that never were
  auto put = [&](const std::string& md) { CHECK(pc.Put("/api/notes/" + std::to_string(bio), json{{"markdown", md}}.dump(), J)->status == 200); };
  put("Zwei >> 2");
  CHECK(send({given("Eins", now - 1000, 3), given("Vier", now - 1000, 3)})["reviews"] == json({"ok", "gone"}));
  put("Eins >> 1\n\nZwei >> 2\n\nDrei >> 3\n\nVier >> 4");
  CHECK(cards()["Eins"]["reps"] == 4 && cards()["Vier"]["reps"] == 0);

  // a wrong clock, and nonsense
  CHECK(send({given("Vier", now + day, 3), given("Vier", now - 500 * day, 3), given("Vier", now + 60'000, 3)})["reviews"] == json({"time", "time", "ok"}));
  const std::string x32(32, 'a');
  const json bad = {5, json::object(), {{"ref", ref["Vier"]}, {"at", "x"}, {"rating", 3}}, given("Vier", now, 0), given("Vier", now, 5), {{"ref", "../../etc"}, {"at", now}, {"rating", 3}},
                    {{"ref", ref["Vier"]}, {"at", 1.5}, {"rating", 3}}, {{"ref", x32 + "/" + x32}, {"at", now}, {"rating", 3}}};
  const json said = send(bad)["reviews"];
  for (size_t i = 0; i < bad.size(); i++) CHECK(said[i] == (i == bad.size() - 1 ? "gone" : "bad"));
  CHECK(cards()["Vier"]["reps"] == 1);
  auto status = [&](const char* path, const std::string& body) { return phone.Post(path, body, J)->status; };
  CHECK(status("/api/offline/deliver", json{{"vault", x32}, {"reviews", json::array({given("Vier", now - 5, 3)})}}.dump()) == 409 && cards()["Vier"]["reps"] == 1);
  CHECK(status("/api/offline/deliver", "{}") == 400 && status("/api/offline/deliver", json{{"vault", vault}, {"reviews", 5}}.dump()) == 400);
  CHECK(status("/api/offline/deliver", json{{"vault", vault}, {"reviews", std::vector<int>(1001, 1)}}.dump()) == 400);
  CHECK(status("/api/offline/notes", R"({"ids":["x"]})") == 400 && status("/api/offline/notes", "{}") == 400 && status("/api/offline/notes", json{{"ids", std::vector<int>(201, 1)}}.dump()) == 400);

  // thoughts: once, whatever happened to them since
  auto count = [&] { return json::parse(pc.Get("/api/notes")->body).size(); };
  const size_t notes = count();
  const std::string id(32, 'b');
  const json thought = {{"id", id}, {"text", "Im Zug: Mitose\nMilch kaufen https://example.com"}};
  const json kept = send(json::array(), json::array({thought}))["thoughts"][0];
  CHECK(kept["status"] == "ok" && kept["title"] == "Im Zug: Mitose" && count() == notes + 1);
  CHECK(!json::parse(pc.Get("/api/notes")->body)[0]["path"].get<std::string>().empty());
  CHECK(send(json::array(), {thought, thought})["thoughts"][1]["id"] == kept["id"] && count() == notes + 1);
  CHECK(pc.Delete("/api/notes/" + std::to_string(kept["id"].get<int64_t>()))->status == 204);
  CHECK(send(json::array(), json::array({thought}))["thoughts"][0]["status"] == "ok" && count() == notes);
  CHECK(pc.Post("/api/trash/purge", R"({"keys":"all"})", J)->status == 200);
  CHECK(send(json::array(), json::array({thought}))["thoughts"][0]["status"] == "ok" && count() == notes);
  const json odd = send(json::array(), {5, {{"id", "x"}, {"text", "a"}}, {{"id", std::string(32, 'c')}, {"text", 5}}, {{"id", std::string(32, 'c')}, {"text", " "}}, {{"id", std::string(32, 'c')}, {"text", std::string(1'000'000, 'a')}}})["thoughts"];
  for (const auto& r : odd) CHECK(r["status"] == "bad");
  CHECK(count() == notes);
  // with the second brain it goes where all thoughts go
  CHECK(pc.Put("/api/brain", R"({"on":true,"lang":"de"})", J)->status == 200);
  send(json::array(), json::array({json{{"id", std::string(32, 'd')}, {"text", "Noch einer"}}}));
  CHECK(json::parse(pc.Get("/api/brain")->body)["inbox"].size() == 1);

  // removed: neither reading nor delivering
  const json devices = json::parse(pc.Get("/api/access")->body)["devices"];
  CHECK(pc.Delete("/api/access/devices/" + devices[0]["id"].get<std::string>())->status == 204);
  CHECK(phone.Get("/api/offline/pack")->status == 401 && status("/api/offline/deliver", json{{"vault", vault}}.dump()) == 401);
  server.stop();
  t.join();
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

static void test_passages() {
  // splitting: headings, a question stays with its answers, syntax is gone, long text is cut between sentences
  const std::string long_text = [] {
    std::string s;
    for (int i = 0; i < 80; i++) s += "Satz Nummer " + std::to_string(i) + " über Öl und Wärme. ";
    return s;
  }();
  auto ps = split_note(markdown_to_doc("Vorwort zur [[Zelle|Zellbiologie]].\n\n# Kern\n\nDie {{Hülle}} schützt.\n\n## Aufgaben >>\n\nWas macht er? >>\n\n- DNA lagern\n- Gene steuern\n\n# Lang\n\n" + long_text));
  CHECK(ps.size() >= 5);
  CHECK(ps[0].heading.empty() && ps[0].text == "Vorwort zur Zellbiologie.");
  CHECK(ps[1].heading == "Kern" && ps[1].text == "Die Hülle schützt." && ps[1].anchor == "Die {{Hülle}} schützt.");
  CHECK(ps[2].path == "Kern › Aufgaben" && ps[2].text == "Was macht er?\n- DNA lagern\n- Gene steuern");
  for (size_t i = 3; i < ps.size(); i++) {
    CHECK(ps[i].heading == "Lang" && ps[i].text.size() <= 1400 && ps[i].text.back() == '.');
    json(ps[i].text + ps[i].anchor).dump();  // throws if a character was cut in half
  }
  std::string umlauts;
  for (int i = 0; i < 5000; i++) umlauts += "ü";
  for (const auto& p : split_page(umlauts, 3)) CHECK(p.page == 3 && !json(p.text + p.anchor).dump().empty());
  CHECK(split_note(json::object()).empty() && split_note(markdown_to_doc("")).empty() && split_page("", 1).empty());
  auto pdfs = linked_pdfs(markdown_to_doc("[Skript](/uploads/a%20b.pdf#page=2) [x](https://example.com/c.pdf) [y](/uploads/../d.pdf)"));
  CHECK(pdfs.size() == 1 && pdfs[0].first == "a b.pdf" && pdfs[0].second == "Skript");
  pdfs = linked_pdfs(markdown_to_doc("[Seite 2](attachments/a.pdf#page=2&selection=1,2,3,4)"));
  CHECK(pdfs.size() == 1 && pdfs[0].first == "a.pdf" && pdfs[0].second.empty());
  auto terms = query_terms("Was ist die „Hülle“ des Kerns – und warum?");
  CHECK(terms.size() == 2 && terms[0] == "hülle" && terms[1] == "kerns");
  CHECK(query_terms("\" OR * NEAR(").size() <= 2 && !query_terms("Was ist das?").empty() && query_terms("?!").empty());
  CHECK(term_stem("kerns") == "kern" && term_stem("dna") == "dna");
}

static void test_highlights() {
  auto inlines = [](const std::string& md) { return markdown_to_doc(md)["content"][0]["content"]; };
  auto has = [](const json& n, const char* mark) {
    for (const auto& m : n.value("marks", json::array())) if (m["type"] == mark) return true;
    return false;
  };
  // reaches over other marks, as in Obsidian
  auto c = inlines("vor ==eins **zwei** drei== nach");
  CHECK(c.size() == 5 && !has(c[0], "highlight") && has(c[1], "highlight") && has(c[2], "highlight") && has(c[2], "bold") && has(c[3], "highlight") && !has(c[4], "highlight"));
  for (const char* md : {"vor ==eins **zwei** drei== nach\n", "==**alles**==\n", "==a==b==c==\n", "==zwei  \nZeilen==\n", "==ein [Link](https://a.de) darin==\n", "a \\== b \\==\n",
                         "x\\==y\\==z\n", "==Mark== und $x==y$ und `a==b==c`\n", "- ==Punkt **eins**==\n- zwei\n", "> [!summary]\n> Kurz ==gesagt==.\n"})
    CHECK(doc_to_markdown(markdown_to_doc(md)) == md);
  // not a highlight: comparisons, a single mark, nothing in between, the character used inside
  for (const char* md : {"wenn a == b und c == d", "nur ==eins", "====", "a ==== b"}) {
    c = inlines(md);
    CHECK(c.size() == 1 && c[0]["text"] == md && !c[0].contains("marks"));
  }
  CHECK(inlines("a\x01""b\x01")[0]["text"] == "ab");
  CHECK(!has(inlines("`a==b==c`")[0], "highlight"));
  // the older way of writing it still reads the same
  c = inlines("**==x==**");
  CHECK(c.size() == 1 && has(c[0], "bold") && has(c[0], "highlight"));
}

static void test_ask() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-ask-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  auto wait = [](auto&& done) {
    for (int i = 0; i < 100 && !done(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(done());
  };
  auto status_of = [](auto&& f) {
    try {
      f();
    } catch (const ServiceError& e) {
      return e.status;
    }
    return 200;
  };
  std::ofstream(dir / "t.sources.db") << "this is not a database, it has to be built again";
  int64_t chat = 0;
  for (int run = 0; run < 2; run++) {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    PassageIndex index(store, semantic, (dir / "t.sources.db").string(), dir / "vault" / "attachments");
    semantic.set_listener([&](int64_t id) { index.note_changed(id); }, [&](int64_t id) { index.note_removed(id); });
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);
    Ask ask(store, index, semantic, (dir / "t.chats.db").string());
    McpServer mcp(svc);
    ask.add_tools(mcp);
    auto idle = [&] { return index.pending().notes == 0; };
    auto find = [&](json body) { return ask.search(body)["passages"]; };
    if (run == 0) {
      int64_t cell = svc.create_note_markdown("Zelle", "# Zellkern\n\nDer Zellkern speichert die DNA.\n\n# Ribosomen\n\nRibosomen bauen Proteine.", "Bio")["id"];
      svc.create_note_markdown("Politik", "Der Bundestag wählt den Kanzler. [Original-PDF: Skript.pdf](/uploads/s.pdf)", "Bio2");
      wait(idle);
      auto r = find({{"question", "Was speichert der Zellkern?"}});
      CHECK(r.size() == 1 && r[0]["note_id"] == cell && r[0]["heading"] == "Zellkern" && r[0]["folder"] == "Bio" && r[0]["weak"] == false);
      CHECK(find({{"question", "Was ist mit den Proteinen?"}})[0]["heading"] == "Ribosomen");  // inflected
      CHECK(find({{"question", "Zellkern"}, {"scope", {{"folders", {"Bio2"}}}}}).empty());
      CHECK(find({{"question", "Zellkern"}, {"scope", {{"folders", {"Bio"}}}}}).size() == 1);
      CHECK(find({{"question", "Zellkern"}, {"scope", {{"notes", {cell}}}}}).size() == 1);
      CHECK(find({{"question", "Zellkern"}, {"scope", {{"notes", json::array()}}}}).empty());
      CHECK(find({{"question", "Und warum?"}, {"context", "Was speichert der Zellkern?"}}).size() == 1);
      // edits replace the old passages
      svc.update_note_markdown(cell, "Zelle", "Mitochondrien liefern ATP.");
      wait(idle);
      CHECK(find({{"question", "Zellkern"}}).empty() && find({{"question", "ATP"}}).size() == 1);

      // PDFs
      std::ofstream(dir / "vault" / "attachments" / "s.pdf") << "%PDF";
      std::ofstream(dir / "vault" / "attachments" / "scan.pdf") << "%PDF";
      std::ofstream(dir / "vault" / "secret.pdf") << "%PDF";
      auto src = ask.sources()["pdfs"];
      CHECK(src.size() == 2);
      auto version = [&](const std::string& name) {
        const json all = ask.sources();
        for (const auto& p : all["pdfs"])
          if (p["name"] == name) return p["version"].get<std::string>();
        return std::string();
      };
      ask.set_pdf_text({{"name", "s.pdf"}, {"version", version("s.pdf")}, {"title", "Skript"}, {"pages", {"", "Der Föderalismus verteilt die Macht auf Bund und Länder."}}});
      r = find({{"question", "Föderalismus"}});
      CHECK(r.size() == 1 && r[0]["kind"] == "pdf" && r[0]["page"] == 2 && r[0]["title"] == "Skript" && r[0]["url"] == "/uploads/s.pdf#page=2");
      CHECK(find({{"question", "Föderalismus"}, {"scope", {{"folders", {"Bio2"}}}}}).size() == 1);  // linked from a note in there
      CHECK(find({{"question", "Föderalismus"}, {"scope", {{"folders", {"Bio"}}}}}).empty());
      ask.set_pdf_text({{"name", "scan.pdf"}, {"version", version("scan.pdf")}, {"pages", {"3", ""}}});
      src = ask.sources()["pdfs"];
      for (const auto& p : src)
        CHECK(p["name"] == "s.pdf" ? p["status"] == "ok" && p["empty_pages"] == 1 : p["status"] == "empty" && p["pages"] == 2);
      for (const char* name : {"secret.pdf", "../secret.pdf", "nope.pdf", ""})
        CHECK(status_of([&] { ask.set_pdf_text({{"name", name}, {"version", version("s.pdf")}, {"pages", {"x"}}}); }) == 404);
      CHECK(status_of([&] { ask.set_pdf_text({{"name", "s.pdf"}, {"version", "old"}, {"pages", {"x"}}}); }) == 404);

      // bad input
      for (const json& b : {json::object(), json{{"question", " "}}, json{{"question", 5}}, json{{"question", std::string(21000, 'a')}},
                            json{{"question", "a"}, {"limit", "8"}}, json{{"question", "a"}, {"scope", 1}}, json{{"question", "a"}, {"mode", "x"}},
                            json{{"question", "a"}, {"scope", {{"notes", {"1"}}}}}, json{{"question", "a"}, {"scope", {{"folders", {".."}}}}},
                            json{{"question", "a"}, {"scope", {{"pdfs", "s.pdf"}}}}})
        CHECK(status_of([&] { ask.search(b); }) == 400);
      for (const char* q : {"\"", "a\" OR \"b", "NEAR(", "*", "-", "title:x", "%_", "{}", "Ω≈ç√", "((((("}) CHECK(status_of([&] { ask.search({{"question", q}}); }) == 200);

      // conversations: only known fields are kept
      json m = {{{"role", "user"}, {"content", "Hallo?"}},
                {{"role", "assistant"}, {"content", "Ja [1]"}, {"evil", "x"}, {"passages", {{{"kind", "note"}, {"note_id", cell}, {"title", "Zelle"}, {"text", "ATP"}, {"x", 1}}}}}};
      chat = ask.save_chat(0, {{"title", "Hallo?"}, {"messages", m}})["id"];
      json saved = ask.chat(chat);
      CHECK(saved["messages"].size() == 2 && saved["messages"][1]["passages"][0]["note_id"] == cell && !saved["messages"][1].contains("evil"));
      CHECK(status_of([&] { ask.save_chat(0, {{"messages", {{{"role", "system"}, {"content", "x"}}}}}); }) == 400);
      CHECK(status_of([&] { ask.save_chat(999, {{"title", "x"}}); }) == 404);

      auto reply = mcp.handle({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", "search_passages"}, {"arguments", {{"query", "Föderalismus"}}}}}});
      CHECK((*reply)["result"]["isError"] == false);
      CHECK((*reply)["result"]["content"][0]["text"].get<std::string>().find("page 2") != std::string::npos);
      reply = mcp.handle({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", "search_passages"}, {"arguments", {{"query", 1}}}}}});
      CHECK((*reply)["result"]["isError"] == true);
    } else {
      // everything is still there after a restart; what disappeared meanwhile is forgotten
      wait(idle);
      CHECK(find({{"question", "ATP"}}).size() == 1 && find({{"question", "Föderalismus"}}).size() == 1);
      fs::remove(dir / "vault" / "attachments" / "s.pdf");
      CHECK(ask.sources()["pdfs"].size() == 1 && find({{"question", "Föderalismus"}}).empty());
      svc.delete_note(svc.find_note("Zelle"));
      wait([&] { return find({{"question", "ATP"}}).empty(); });
      CHECK(ask.chats().size() == 1);
      ask.delete_chat(chat);
      CHECK(ask.chats().empty() && status_of([&] { ask.chat(chat); }) == 404);
    }
  }
  fs::remove_all(dir);
}

static void test_brain_and_wiki() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-brain-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  auto status_of = [](auto&& f) {
    try {
      f();
    } catch (const ServiceError& e) {
      return e.status;
    }
    return 200;
  };
  std::ofstream(dir / "t.brain.db") << "this is not a database, the app must start anyway";
  int64_t wiki_id = 0;
  for (int run = 0; run < 2; run++) {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    PassageIndex index(store, semantic, (dir / "t.sources.db").string(), dir / "vault" / "attachments");
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);
    Ask ask(store, index, semantic, (dir / "t.chats.db").string());
    Brain brain(store, vault, svc, (dir / "t.brain.db").string());
    Wiki wiki(store, index, svc, ask, (dir / "t.wiki.db").string());
    svc.on_folder_moved = [&](const std::string& a, const std::string& b) { brain.follow_folder(a, b), wiki.follow_folder(a, b); };
    auto find = [](const json& list, const std::string& path) {
      for (const auto& i : list) if (i["path"] == path) return i;
      return json();
    };
    if (run == 1) {
      // still there after a restart
      CHECK(brain.overview()["on"] == true && !find(brain.overview()["projects"], "Projekte/Referat").is_null());
      CHECK(wiki.get(wiki_id)["pages"].size() == 1 && wiki.get(wiki_id)["run"]["done"] == 3);
      wiki.remove(wiki_id);
      CHECK(wiki.list().empty() && svc.find_note("Zellkern") != 0);  // the pages stay
      continue;
    }

    // ---- off: nothing to see, nothing written
    CHECK(fs::exists(dir / "t.brain.db.damaged"));
    CHECK(brain.overview() == json({{"on", false}, {"wiki", false}}));
    CHECK(status_of([&] { brain.capture({{"text", "x"}}); }) == 409);
    CHECK(status_of([&] { brain.create_project({{"name", "x"}}); }) == 409);
    svc.create_note_markdown("Alt", "x", "02 - Areas/Sport");
    json o = brain.set_options({{"on", true}, {"lang", "de"}});
    CHECK(o["homes"]["areas"] == "02 - Areas" && o["homes"]["inbox"] == "Eingang" && o["areas"].size() == 1);  // existing folders are recognised
    CHECK(vault.folders().size() == 2);                                                                      // and none is created
    for (json bad : {json{{"on", 1}}, json{{"homes", 1}}, json{{"homes", {{"inbox", 1}}}}, json{{"homes", {{"inbox", "Projekte"}}}}, json{{"homes", {{"inbox", "../"}}}},
                     json{{"homes", {{"archive", "Eingang/Archiv"}}}}, json{{"folders", {{"a", "inbox"}}}}, json{{"folders", {{"..", "areas"}}}}, json{{"folders", json::array({1})}}})
      CHECK(status_of([&] { brain.set_options(bad); }) == 400);

    // ---- capture
    auto text_of = [&](const json& r) { return svc.note_markdown(r["id"].get<int64_t>()); };
    json c = brain.capture({{"text", "  Kaffee kaufen  "}});
    CHECK(c["title"] == "Kaffee kaufen" && text_of(c).empty() && fs::exists(dir / "vault" / "Eingang" / "Kaffee kaufen.md"));
    c = brain.capture({{"text", "Idee\n\nsiehe https://a.de/b_(c). Und <b>mehr</b>"}});
    CHECK(c["title"] == "Idee" && text_of(c) == "siehe [https://a.de/b\\_(c)](https://a.de/b_(c)). Und \\<b>mehr\\</b>\n");
    c = brain.capture({{"text", "https://www.example.com/seite?x=1"}});
    CHECK(c["title"] == "example.com" && text_of(c).find("](https://www.example.com/seite?x=1)") != std::string::npos);
    c = brain.capture({{"text", "javascript:alert(1) data:text/html,x"}, {"title", "Titel"}});
    CHECK(c["title"] == "Titel" && text_of(c).find("](") == std::string::npos);
    std::string words;
    for (int i = 0; i < 100; ++i) words += "Wörter ";
    c = brain.capture({{"text", words}});
    CHECK(c["title"].get<std::string>().size() < 90 && text_of(c).size() > 700);  // nothing of a long thought is lost
    CHECK(status_of([&] { brain.capture({{"text", " \n "}}); }) == 400 && status_of([&] { brain.capture({{"text", 5}}); }) == 400);
    CHECK(brain.overview()["inbox"].size() == 5 && brain.overview()["inbox"][0]["title"] == "Kaffee kaufen");

    // ---- projects
    CHECK(brain.create_project({{"name", "Referat"}, {"goal", "Note 1"}, {"due", "2028-02-29"}})["path"] == "Projekte/Referat");
    CHECK(status_of([&] { brain.create_project({{"name", "Referat"}}); }) == 409);
    for (json bad : {json{{"name", ""}}, json{{"name", "a/b"}}, json{{"name", ".."}}, json{{"name", "x"}, {"due", "2027-02-29"}}, json{{"name", "x"}, {"due", "morgen"}}, json{{"name", "x"}, {"goal", 1}}})
      CHECK(status_of([&] { brain.create_project(bad); }) == 400);
    svc.create_note_markdown("Gliederung", "x", "Projekte/Referat/Entwurf");
    svc.create_note_markdown("Lose", "x", "Projekte");
    json p = find(brain.overview()["projects"], "Projekte/Referat");
    CHECK(p["goal"] == "Note 1" && p["due"] == "2028-02-29" && p["notes"] == 1 && brain.overview()["loose"]["projects"] == 1);
    svc.create_note_markdown("Buch", "x", "Uni/Bio");
    brain.set_options({{"folders", {{"Uni/Bio", "projects"}}}});
    CHECK(brain.overview()["projects"].size() == 2);
    brain.update_project({{"path", "Uni/Bio"}, {"goal", "Schein"}});
    // finishing moves the folder in one step, and back to where it was
    CHECK(brain.archive({{"path", "Uni/Bio"}})["path"] == "Archiv/Bio");
    CHECK(fs::exists(dir / "vault" / "Archiv" / "Bio" / "Buch.md"));
    p = find(brain.overview()["archive"], "Archiv/Bio");
    CHECK(p["goal"] == "Schein" && p["from"] == "Uni/Bio" && brain.overview()["projects"].size() == 1);
    CHECK(brain.reopen({{"path", "Archiv/Bio"}})["path"] == "Uni/Bio");
    p = find(brain.overview()["projects"], "Uni/Bio");
    CHECK(p["goal"] == "Schein" && p["notes"] == 1 && brain.overview()["archive"].empty());
    // two with the same name do not get in each other's way
    svc.create_folder("Archiv/Referat");
    CHECK(brain.archive({{"path", "Projekte/Referat"}})["path"] == "Archiv/Referat 2");
    CHECK(brain.reopen({{"path", "Archiv/Referat 2"}})["path"] == "Projekte/Referat");
    CHECK(status_of([&] { brain.archive({{"path", "Eingang"}}); }) == 404 && status_of([&] { brain.archive({{"path", "../x"}}); }) == 404);
    // folders renamed in the sidebar keep their meaning
    svc.rename_folder("Uni", "Studium");
    CHECK(find(brain.overview()["projects"], "Studium/Bio")["goal"] == "Schein");
    svc.rename_folder("Eingang", "Neu");
    CHECK(brain.overview()["inbox"].size() == 5 && brain.overview()["homes"]["inbox"] == "Neu");
    CHECK(brain.suggest(svc.find_note("Idee")).empty());  // no model
    CHECK(status_of([&] { brain.suggest(9999); }) == 404);

    // ---- wiki
    const int64_t cell = svc.create_note_markdown("Zelle", "# Kern\n\nDer Zellkern speichert die DNA.", "Bio")["id"];
    svc.create_note_markdown("Leer", "", "Bio");
    CHECK(status_of([&] { wiki.create({{"title", "W"}, {"folder", "/"}}); }) == 400 && status_of([&] { wiki.create({{"title", "a|b"}, {"folder", "W"}}); }) == 400);
    json w = wiki.create({{"title", "Bio-Wiki"}, {"folder", "Bio/Wiki"}, {"scope", {{"folders", {"Bio"}}, {"x", 1}}}});
    wiki_id = w["id"];
    CHECK(!w["scope"].contains("x") && status_of([&] { wiki.create({{"title", "W"}, {"folder", "Bio/Wiki"}}); }) == 409);
    json src = wiki.sources(wiki_id);
    CHECK(src.size() == 1 && src[0]["note_id"] == cell && src[0]["chars"] == 31);
    json t = wiki.source_text(wiki_id, {{"key", src[0]["key"]}});
    CHECK(t["hash"] == src[0]["hash"] && t["passages"].size() == 1 && t["passages"][0]["heading"] == "Kern");
    CHECK(status_of([&] { wiki.source_text(wiki_id, {{"key", "note:../../etc/passwd"}}); }) == 404);
    svc.update_note_markdown(cell, "Zelle", "# Kern\n\nAnders.");
    CHECK(wiki.sources(wiki_id)[0]["hash"] != src[0]["hash"]);
    // a page is written into the folder of the wiki, and is not one of its own sources
    json a = wiki.apply(wiki_id, {{"key", "k"}, {"title", "Zellkern"}, {"markdown", "* Speichert DNA ([[Zelle#Kern|Zelle]])"}});
    const int64_t page = a["note_id"];
    CHECK(fs::exists(dir / "vault" / "Bio" / "Wiki" / "Zellkern.md") && wiki.sources(wiki_id).size() == 1);
    json g = wiki.get(wiki_id)["pages"][0];
    CHECK(g["edited"] == false && g["note_id"] == page);
    // edited by hand: seen, and not overwritten by a proposal that does not know it
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    svc.update_note_markdown(page, "Zellkern", "Meins");
    json next = {{"key", "k"}, {"title", "Zellkern"}, {"markdown", "Neu"}, {"seen", g["updated_at"]}};
    CHECK(status_of([&] { wiki.apply(wiki_id, next); }) == 409 && svc.note_markdown(page) == "Meins\n");
    g = wiki.get(wiki_id)["pages"][0];
    CHECK(g["edited"] == true);
    svc.move_note(page, "Bio");  // moved by the user: still the same page
    next["seen"] = g["updated_at"];
    CHECK(wiki.apply(wiki_id, next)["note_id"] == page && svc.note_markdown(page) == "Neu\n");
    bool kept = false;
    for (const auto& v : store.versions(page)) kept = kept || (v.reason == "ai" && v.title == "Zellkern");
    CHECK(kept);
    for (json bad : {json{{"key", "x"}, {"title", "../a"}, {"markdown", " "}}, json{{"key", "x"}, {"title", "[[a]]"}, {"markdown", "x"}}, json{{"key", ""}, {"title", "a"}, {"markdown", "x"}},
                     json{{"key", "x"}, {"title", "a"}, {"markdown", 1}}})
      CHECK(status_of([&] { wiki.apply(wiki_id, bad); }) == 400);
    CHECK(status_of([&] { wiki.apply(99, next); }) == 404);
    // what the user wrote into the page is not taken for a text of the AI
    g = wiki.get(wiki_id)["pages"][0];
    wiki.apply(wiki_id, {{"key", g["key"]}, {"title", g["title"]}, {"markdown", "Neu.\n\nVon mir.\n"}, {"base", "Neu.\n"}, {"seen", g["updated_at"]}});
    CHECK(wiki.get(wiki_id)["pages"][0]["base"] == "Neu.\n" && wiki.get(wiki_id)["pages"][0]["edited"] == true);
    // a title is never a path
    wiki.apply(wiki_id, {{"key", "e"}, {"title", "../../evil"}, {"markdown", "x"}});
    CHECK(!fs::exists(dir / "evil.md") && fs::exists(dir / "vault" / "Bio" / "Wiki" / "-..-evil.md"));
    g = wiki.get(wiki_id)["pages"][1];
    CHECK(status_of([&] { wiki.drop_page(wiki_id, {{"key", "e"}, {"seen", 1}}); }) == 409);
    wiki.drop_page(wiki_id, {{"key", "e"}, {"seen", g["updated_at"]}});
    CHECK(svc.trash().size() == 1 && wiki.get(wiki_id)["pages"].size() == 1);
    // unfinished work; a second window cannot write over it
    CHECK(wiki.save_run(wiki_id, {{"rev", 0}, {"run", {{"done", 2}}}})["rev"] == 1);
    CHECK(status_of([&] { wiki.save_run(wiki_id, {{"rev", 0}, {"run", {{"done", 9}}}}); }) == 409);
    CHECK(status_of([&] { wiki.save_run(wiki_id, {{"rev", 1}, {"run", nullptr}, {"state", 5}}); }) == 400);
    CHECK(wiki.save_run(wiki_id, {{"rev", 1}, {"run", {{"done", 3}}}, {"state", {{"v", 1}}}})["rev"] == 2 && wiki.get(wiki_id)["state"]["v"] == 1);
    svc.rename_folder("Bio", "Biologie");
    CHECK(wiki.get(wiki_id)["folder"] == "Biologie/Wiki" && wiki.sources(wiki_id).size() == 1);
  }
  fs::remove_all(dir);
}

static int canvas_status(const std::function<void()>& f) {
  try {
    f();
    return 200;
  } catch (const ServiceError& e) {
    return e.status;
  }
}

static void test_canvas() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-canvas-" + std::to_string(getpid())), root = dir / "vault";
  fs::remove_all(dir);
  fs::create_directories(root / "Bio");
  std::ofstream(dir / "outside.png") << "secret";
  auto text_of = [&](const std::string& p) {
    std::ifstream in(root / p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    CanvasFiles c(root);
    Vault vault(store, root, [](int64_t) {}, [](int64_t) {});
    vault.on_moved = [&](const std::string& a, const std::string& b) { c.follow(a, b); };
    Service svc(store, semantic, vault);
    const int64_t cell = svc.create_note("Zelle", "Text", "Bio")["id"];

    // a file as Obsidian writes it, with fields nobody knows
    const std::string board =
        "{\n\t\"nodes\":[\n\t\t{\"id\":\"a\",\"type\":\"file\",\"file\":\"Bio/Zelle.md\",\"x\":0,\"y\":-10.5,\"width\":400,\"height\":300,\"zebra\":{\"b\":1,\"a\":[2]}},\n"
        "\t\t{\"id\":\"b\",\"type\":\"text\",\"text\":\"Größe der <b>Zelle</b>\",\"x\":1,\"y\":1,\"width\":1,\"height\":1},\n"
        "\t\t{\"id\":\"c\",\"type\":\"hologram\",\"x\":\"odd\"}\n\t],\n\t\"edges\":[\n\t\t{\"id\":\"e\",\"fromNode\":\"a\",\"toNode\":\"b\",\"label\":\"zeigt\"}\n\t],\n\t\"metadata\":{\"version\":\"1.0-1.0\"}\n}";
    std::ofstream(root / "Bio" / "Tafel.canvas", std::ios::binary) << board;
    CHECK(c.list().size() == 1 && c.list()[0]["path"] == "Bio/Tafel.canvas" && c.list()[0]["title"] == "Tafel");
    json r = c.read("Bio/Tafel.canvas");
    CHECK(r["readable"] == true && r["text"] == board);
    // saving the same thing keeps the file byte by byte
    const std::string hash = c.write("Bio/Tafel.canvas", board, r["hash"], false)["hash"];
    CHECK(r["hash"] == hash && text_of("Bio/Tafel.canvas") == board);
    CHECK(c.search("größe ZELLE").size() == 1 && c.search("zeigt")[0]["snippet"].get<std::string>().find("<b>zeigt</b>") != std::string::npos);
    CHECK(c.search("tafel").size() == 1 && c.search("nirgends").empty() && c.search("  ").empty());

    // the card follows its note: renamed here, moved here, folder renamed, moved in another app
    svc.update_note(cell, "Kern", "Text");
    CHECK(text_of("Bio/Tafel.canvas").find("\"file\":\"Bio/Kern.md\"") != std::string::npos);
    CHECK(text_of("Bio/Tafel.canvas").find("\"zebra\":{\"b\":1,\"a\":[2]}") != std::string::npos && text_of("Bio/Tafel.canvas").find("-10.5") != std::string::npos);
    svc.move_note(cell, "Neu");
    CHECK(text_of("Bio/Tafel.canvas").find("\"Neu/Kern.md\"") != std::string::npos);
    svc.rename_folder("Neu", "Alt");
    CHECK(text_of("Bio/Tafel.canvas").find("\"Alt/Kern.md\"") != std::string::npos);
    vault.scan();
    fs::rename(root / "Alt" / "Kern.md", root / "Kern.md");
    vault.scan();
    CHECK(text_of("Bio/Tafel.canvas").find("\"file\":\"Kern.md\"") != std::string::npos);

    // changed outside meanwhile: never overwritten silently
    CHECK(canvas_status([&] { c.write("Bio/Tafel.canvas", "{}", hash, false); }) == 409);
    const std::string outside = text_of("Bio/Tafel.canvas");
    c.write("Bio/Tafel.canvas", R"({"nodes":[{"id":"n"}]})", hash, true);
    CHECK(text_of("Bio/Tafel (conflict).canvas") == outside && text_of("Bio/Tafel.canvas").find("\"n\"") != std::string::npos);
    c.remove("Bio/Tafel (conflict).canvas");

    // most of a canvas disappears in small steps: the full one is in the trash
    json big = {{"nodes", json::array()}};
    for (int i = 0; i < 8; i++) big["nodes"].push_back({{"id", std::to_string(i)}});
    std::string h = c.create("", "Groß/Tafel", big.dump())["hash"];
    CHECK(fs::exists(root / fs::path(u8"Groß-Tafel.canvas")));
    const std::string big_path = c.search("Groß")[0]["path"];
    while (big["nodes"].size() > 1) {
      big["nodes"].erase(big["nodes"].size() - 1);
      h = c.write(big_path, big.dump(), h, false)["hash"];
    }
    json trash = c.trash();
    CHECK(trash.size() == 2);
    for (const auto& t : trash) {
      CHECK(t["kind"] == "canvas" && CanvasFiles::is_trash_key(t["key"]));
      CHECK(c.restore(t["key"]));
    }
    CHECK(c.trash().empty() && c.list().size() == 4);
    size_t most = 0;
    for (const auto& f : c.list()) most = std::max(most, json::parse(c.read(f["path"])["text"].get<std::string>())["nodes"].size());
    CHECK(most == 8);

    // names: moving, taken names, nothing outside the vault
    CHECK(c.move("Bio/Tafel.canvas", "Physik", "Tafel")["path"] == "Physik/Tafel.canvas");
    CHECK(c.create("Physik", "Tafel", "")["path"] == "Physik/Tafel 2.canvas");
    CHECK(c.move("Physik/Tafel 2.canvas", "Physik", "Tafel")["path"] == "Physik/Tafel 2.canvas" || fs::exists(root / "Physik" / "Tafel.canvas"));
    CHECK(c.create("../../x", "../y", "")["path"].get<std::string>().find("..") == std::string::npos);
    std::ofstream(root / "bild.png") << "png";
    std::string type;
    CHECK(c.media("bild.png", type) == root / "bild.png" && type == "image/png");
    std::ofstream(dir / "outside.canvas") << "{}";
    std::error_code ec;
    fs::create_symlink(dir / "outside.png", root / "link.png", ec);
    fs::create_symlink(dir / "outside.canvas", root / "link.canvas", ec);
    fs::create_directory_symlink(dir, root / "links", ec);
    for (const char* p : {"../outside.png", "link.png", "links/outside.png", "/etc/passwd", "Kern.md", ".trash/x.png", "Bio/../bild.png", "Bio//bild.png", "", "bild.png/", "a\\b.png"})
      CHECK(canvas_status([&] { c.media(p, type); }) == 404);
    for (const char* p : {"../outside.canvas", "link.canvas", "links/outside.canvas", "Kern.md", "", ".canvas", ".trash/x.canvas"}) {
      CHECK(canvas_status([&] { c.read(p); }) == 404);
      CHECK(canvas_status([&] { c.write(p, "{}", "", true); }) == 404);
      CHECK(canvas_status([&] { c.remove(p); }) == 404);
      CHECK(canvas_status([&] { c.move(p, "", "x"); }) == 404);
    }
    CHECK(!c.restore(".trash/../../outside.canvas") && !c.purge(".trash/../Physik/Tafel.canvas"));

    // files that are no canvas are shown as such and stay as they are
    for (const std::string bad : {std::string("[1]"), std::string("{\"nodes\":5}"), std::string("not json"), std::string("{\"a\":\"\xff\"}"), std::string(5000, '[')}) {
      std::ofstream(root / "bad.canvas", std::ios::binary) << bad;
      CHECK(c.read("bad.canvas")["readable"] == false);
      CHECK(canvas_status([&] { c.create("", "x", bad); }) == 400);
      c.follow("Kern.md", "Kern2.md");
      CHECK(text_of("bad.canvas") == bad);
    }
    std::ofstream(root / "empty.canvas").flush();
    CHECK(c.read("empty.canvas")["readable"] == true);
  }
  fs::remove_all(dir);
}

// Notes published under a link: nothing else may be reachable without signing in.
static void test_shares() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-shares-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "public" / "p");
  std::ofstream(dir / "public" / "index.html") << "<html>";
  std::ofstream(dir / "public" / "p" / "file.html") << "secret";
  fs::create_directories(dir / "vault" / "attachments");
  std::ofstream(dir / "vault" / "attachments" / "x.png") << "secret";
  std::ofstream(dir / "vault" / "Other.md") << "secret text of another note";
  const char* J = "application/json";
  auto run = [&](const std::string& password, bool desktop, const std::function<void(httplib::Client&)>& f) {
    ServerOptions o;
    o.port = 0;
    o.lan_port = 0;
    o.default_vault = dir / "vault";
    o.settings_file = dir / (password.empty() ? "open" : "closed") / "settings.json";
    o.static_dir = (dir / "public").string();
    o.password = password;
    o.desktop = desktop;
    SynapseServer server(o);
    std::thread t([&] { server.run(); });
    httplib::Client c("127.0.0.1", server.wait_until_ready());
    c.set_keep_alive(true);
    f(c);
    server.stop();
    t.join();
  };
  const std::string page = "<!doctype html><title>Mine</title>the published text";
  std::string kept;  // the link that has to work after a restart
  auto body = [&](json more) {
    json b = {{"note_id", 1}, {"title", "Mine"}, {"html", page}, {"version", 5}};
    b.update(more);
    return b.dump();
  };

  run("long password", false, [&](httplib::Client& visitor) {
    auto in = visitor.Post("/api/auth/login", R"({"password":"long password","name":"me"})", J);
    const std::string cookie = in->get_header_value("Set-Cookie");
    const httplib::Headers me{{"Cookie", cookie.substr(0, cookie.find(';'))}};
    const int64_t note = json::parse(visitor.Post("/api/notes", me, R"({"title":"Mine","content":"private draft"})", J)->body)["id"];
    auto publish = [&](json more) {
      more["note_id"] = note;
      return visitor.Post("/api/shares", me, body(more), J);
    };
    // off until switched on
    CHECK(json::parse(visitor.Get("/api/shares", me)->body)["enabled"] == false);
    CHECK(publish(json::object())->status == 409);
    CHECK(visitor.Put("/api/shares", me, R"({"enabled":true})", J)->status == 200);
    CHECK(visitor.Put("/api/shares", me, R"({"enabled":1})", J)->status == 400);

    // managing links needs a login, and more than the key of a program
    const std::string key = json::parse(visitor.Post("/api/access/keys", me, R"({"name":"mcp"})", J)->body)["token"];
    const httplib::Headers program{{"Authorization", "Bearer " + key}};
    CHECK(visitor.Get("/api/notes", program)->status == 200);
    for (const auto& h : {httplib::Headers{}, program}) {
      const int want = h.empty() ? 401 : 403;
      CHECK(visitor.Get("/api/shares", h)->status == want);
      CHECK(visitor.Post("/api/shares", h, body({{"note_id", note}}), J)->status == want);
      CHECK(visitor.Put("/api/shares/1", h, "{}", J)->status == want);
      CHECK(visitor.Delete("/api/shares/1", h)->status == want);
      CHECK(visitor.Post("/api/save-file", h, "{}", J)->status == want);
    }
    CHECK(visitor.Post("/api/save-file", me, "{}", J)->status == 409);

    for (const json& bad : {json{{"title", 5}}, json{{"html", "<p>no page"}}, json{{"version", "x"}}, json{{"password", "short"}}, json{{"password", 5}}, json{{"expires_at", 5}}, json{{"expires_at", "x"}}})
      CHECK(publish(bad)->status == 400);
    CHECK(visitor.Post("/api/shares", me, body({{"note_id", 999}}), J)->status == 404);
    CHECK(json::parse(visitor.Get("/api/shares", me)->body)["pages"].empty());

    auto made = publish(json::object());
    CHECK(made->status == 201);
    const json share = json::parse(made->body);
    const std::string path = share["path"], id = std::to_string(share["id"].get<int64_t>());
    CHECK(path.size() == 3 + 48 && share["note_id"] == note && share["password"] == false && share["version"] == 5);

    auto seen = visitor.Get(path);
    CHECK(seen->status == 200 && seen->body == page);
    const std::string csp = seen->get_header_value("Content-Security-Policy");
    CHECK(csp.find("default-src 'none'") == 0 && csp.find("script-src") == std::string::npos && csp.find("; sandbox") != std::string::npos && csp.find("allow-scripts") == std::string::npos && csp.find("allow-same-origin") == std::string::npos);
    CHECK(seen->get_header_value("X-Robots-Tag").find("noindex") == 0 && seen->get_header_value("Referrer-Policy") == "no-referrer");
    CHECK(seen->get_header_value("Cache-Control") == "no-store" && seen->get_header_value("X-Content-Type-Options") == "nosniff" && seen->get_header_value("X-Frame-Options") == "DENY");
    CHECK(!seen->has_header("Set-Cookie") && !seen->has_header("Access-Control-Allow-Origin"));
    CHECK(visitor.Head(path)->status == 200 && visitor.Head(path)->body.empty());
    CHECK(visitor.Get(path, httplib::Headers{{"Host", "notes.example.com"}, {"Origin", "https://evil.example"}})->status == 200);

    // nothing else through that door, whatever is behind the link
    const std::string missing = visitor.Get("/p/" + std::string(48, '0'))->body;
    for (const std::string& p : {std::string("/p"), std::string("/p/"), std::string("/p/file.html"), path + "/", path + "/x.png", path + "0", path.substr(0, 50), path + "/../../api/notes", path + "/..%2f..%2fapi%2fnotes",
                                 std::string("/p/../api/notes"), std::string("/p/%2e%2e/api/notes"), std::string("/p/../uploads/x.png"), std::string("/p/..%2fuploads%2fx.png"), std::string("/p/api/notes"), "/p/" + std::string(48, 'G'),
                                 path + "%00", path + "%0a", "/p/" + id, std::string("/p/%ff%fe"), "/p/" + std::string(5000, 'a')}) {
      auto r = visitor.Get(p);
      CHECK(r && r->status == 404 && r->body == missing);
    }
    for (const std::string& p : {std::string("/P/") + path.substr(3), "//p/" + path.substr(3), "/x" + path, std::string("/pp")}) CHECK(visitor.Get(p)->status == 401);
    // knowing a link does not count as being signed in anywhere
    const std::string token = path.substr(3);
    for (const char* p : {"/api/notes", "/api/notes/1", "/uploads/x.png", "/api/tree", "/api/settings", "/api/canvas/file?path=x.png", "/api/search?q=secret", "/mcp"})
      for (const auto& h : {httplib::Headers{{"Authorization", "Bearer " + token}}, httplib::Headers{{"Cookie", "synapse_session=" + token}}, httplib::Headers{{"Referer", "http://127.0.0.1" + path}}})
        CHECK(visitor.Get(p, h)->status == 401);
    for (const std::string& p : {path, std::string("/p/x"), path + "/api/notes"}) {
      CHECK(visitor.Put(p, "{}", J)->status == 404);
      CHECK(visitor.Delete(p)->status == 404);
      CHECK(visitor.Options(p)->status == 404 && !visitor.Options(p)->has_header("Access-Control-Allow-Methods"));
    }
    const char* F = "application/x-www-form-urlencoded";
    CHECK(visitor.Post(path, std::string(5000, 'a'), F)->status == 413);
    CHECK(visitor.Post(path, "{}", J)->status == 413);
    CHECK(visitor.Post("/p/x", "password=x", F)->status == 404);

    // later changes to the note stay private; publishing again keeps the link
    visitor.Put("/api/notes/" + std::to_string(note), me, R"({"title":"Mine","content":"secret draft"})", J);
    CHECK(visitor.Get(path)->body == page);
    auto again = publish({{"html", page + " two"}, {"version", 6}});
    CHECK(json::parse(again->body)["path"] == path && visitor.Get(path)->body == page + " two");

    // password
    CHECK(json::parse(visitor.Put("/api/shares/" + id, me, R"({"password":"sesame"})", J)->body)["password"] == true);
    auto prompt = visitor.Get(path);
    CHECK(prompt->status == 200 && prompt->body.find("published") == std::string::npos && prompt->body.find("Mine") == std::string::npos && prompt->body.find("type=\"password\"") != std::string::npos);
    CHECK(prompt->get_header_value("Content-Security-Policy").find("form-action 'self'") != std::string::npos);
    CHECK(visitor.Get(path, httplib::Headers{{"Accept-Language", "de-DE"}})->body.find("Passwort") != std::string::npos);
    CHECK(visitor.Post(path, "password=wrong", F)->status == 403);
    CHECK(visitor.Post(path, "", F)->status != 200);
    CHECK(visitor.Get(path + "?password=sesame")->body.find("published") == std::string::npos);  // would end up in logs
    auto opened = visitor.Post(path, httplib::Headers{{"Origin", "null"}}, "password=sesame", F);
    CHECK(opened->status == 200 && opened->body == page + " two" && !opened->has_header("Set-Cookie"));
    for (int i = 0; i < 5; i++) visitor.Post(path, "password=wrong", F);
    CHECK(visitor.Post(path, "password=sesame", F)->status == 429);
    CHECK(json::parse(visitor.Get("/api/shares", me)->body).dump().find("pbkdf2") == std::string::npos);
    CHECK(visitor.Put("/api/shares/" + id, me, R"({"password":null})", J)->status == 200 && visitor.Get(path)->status == 200);

    // end date
    const int64_t soon = now_ms() + 400;
    CHECK(visitor.Put("/api/shares/" + id, me, json{{"expires_at", soon}}.dump(), J)->status == 200 && visitor.Get(path)->status == 200);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(visitor.Get(path)->body == missing && visitor.Post(path, "password=x", F)->status == 404);
    CHECK(json::parse(visitor.Get("/api/shares", me)->body)["pages"][0]["expired"] == true);
    CHECK(visitor.Put("/api/shares/" + id, me, R"({"expires_at":null})", J)->status == 200 && visitor.Get(path)->status == 200);

    // all links off at once, note in the trash, link removed
    visitor.Put("/api/shares", me, R"({"enabled":false})", J);
    CHECK(visitor.Get(path)->body == missing);
    visitor.Put("/api/shares", me, R"({"enabled":true})", J);
    CHECK(visitor.Get(path)->status == 200);
    visitor.Delete("/api/notes/" + std::to_string(note), me);
    CHECK(visitor.Get(path)->body == missing);
    CHECK(json::parse(visitor.Get("/api/shares", me)->body)["pages"][0]["note_id"].is_null());
    CHECK(visitor.Delete("/api/shares/" + id, me)->status == 204 && visitor.Get(path)->body == missing);
    CHECK(visitor.Delete("/api/shares/" + id, me)->status == 404 && visitor.Put("/api/shares/" + id, me, "{}", J)->status == 404);

    const int64_t second = json::parse(visitor.Post("/api/notes", me, R"({"title":"Second","content":"x"})", J)->body)["id"];
    kept = json::parse(visitor.Post("/api/shares", me, body({{"note_id", second}}), J)->body)["path"];
    CHECK(visitor.Get(kept)->status == 200);
    // paired devices come through another port, which has no published pages
    const int lan = json::parse(visitor.Put("/api/access", me, R"({"lan":true})", J)->body)["lan"]["port"];
    httplib::Client phone("127.0.0.1", lan);
    CHECK(phone.Get(kept)->status == 401 && phone.Post(kept, "password=x", F)->status == 401);
    visitor.Put("/api/access", me, R"({"lan":false})", J);

    // somebody hammering the address is slowed down, whoever is signed in is not
    int slowed = 0;
    for (int i = 0; i < 400; i++) slowed += visitor.Get("/p/x")->status == 429;
    CHECK(slowed > 50 && visitor.Get("/api/notes", me)->status == 200);
  });
  run("long password", false, [&](httplib::Client& c) { CHECK(c.Get(kept)->status == 200); });
  // without a password, and in the desktop app, there are no links; what was published is not reachable
  for (const bool desktop : {false, true})
    run("", desktop, [&](httplib::Client& c) {
      const json view = json::parse(c.Get("/api/shares")->body);
      CHECK(view["missing"] == (desktop ? "desktop" : "password") && view["enabled"] == false && view["pages"].empty());
      CHECK(c.Get(kept)->status == 404);
      CHECK(c.Put("/api/shares", R"({"enabled":true})", J)->status == 409);
      CHECK(c.Post("/api/shares", body(json::object()), J)->status == 409);
    });
  fs::remove_all(dir);
}

static void test_pdf() {
  // archive with a stored, a fixed and a dynamic Huffman entry, made with Python's zipfile
  const std::string hex =
      "504b0304140000000000000021508316dc8c01000000010000000b000000612f6f746865722e74787478504b030414000000080000002150342a6e5a070000000c00000009000000666978"
      "65642e7478744b4c4a4e842100504b030414000000080000002150d2ad49f5dc000000cf0d0000080000006c6f6e672e747874ed93b911c3300c045b51097cc447ad3857a6fe6327dcf58c"
      "983a44240aefe1804bc7e77e9efbc8eb7baeef85bdaf4769eb51b19cc4749226552a4978ceb11ea3e022949c8ee5b2136546020d310dd7251a913b8a31b81a75263d6955c0377135920a3d"
      "a7f33a26e919cb044e1717052b75b2ddc107d049bd41aba1a56e8f2dd8740bf6774b41084ba042cfdb780e2c0592224d122795922ba5d0ef427e2b7269ae1138aedae57b0e1e8827d3b7b3"
      "32c9c9c1e7714abfa7283ee6ad9b0c140621e45024bdfe4359a1ac5056282b9415ca0a6585b24259a1acbf2beb0b504b01021403140000000000000021508316dc8c01000000010000000b"
      "0000000000000000000000800100000000612f6f746865722e747874504b0102140314000000080000002150342a6e5a070000000c00000009000000000000000000000080012a00000066"
      "697865642e747874504b0102140314000000080000002150d2ad49f5dc000000cf0d00000800000000000000000000008001580000006c6f6e672e747874504b05060000000003000300a6"
      "0000005a0100000000";
  std::string zip;
  for (size_t i = 0; i < hex.size(); i += 2) zip += static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16));
  std::string expected;
  for (int i = 0; i < 400; ++i) expected += std::to_string(i * i % 97) + " Zelle ";
  CHECK(unzip_entry(zip, "a/other.txt", 100) == "x" && unzip_entry(zip, "fixed.txt", 100) == "abcabcabcabc" && unzip_entry(zip, "long.txt", 10000) == expected);
  auto fails = [](auto&& f) {
    try {
      f();
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  CHECK(fails([&] { unzip_entry(zip, "none", 100); }) && fails([&] { unzip_entry(zip, "long.txt", 100); }) && fails([&] { unzip_entry("", "x", 1); }));
  for (size_t i = 0; i < zip.size(); ++i) {  // damaged anywhere: an error or a wrong text, never a crash
    std::string broken = zip;
    broken[i] = static_cast<char>(broken[i] ^ 0x55);
    fails([&] { unzip_entry(broken, "long.txt", 10000); });
    fails([&] { unzip_entry(zip.substr(0, i), "fixed.txt", 10000); });
  }

  // reading order: a heading, two columns, a footer; and a table row by row
  auto line = [](const std::string& text, float x, float y, float w) {
    Ocr::Line l;
    l.text = text;
    const float box[] = {x, y, x + w, y, x + w, y + 20, x, y + 20};
    std::copy(std::begin(box), std::end(box), l.box);
    return l;
  };
  std::vector<Ocr::Line> lines = {line("R1", 520, 100, 400), line("L2 Wasser-", 50, 130, 400), line("Kopf", 50, 20, 860), line("L1", 50, 101, 400),
                                  line("R2", 520, 131, 400), line("stoff", 50, 160, 400), line("Fuß", 50, 700, 860), line("R3", 520, 161, 400)};
  sort_reading_order(lines);
  CHECK(Ocr::running_text(lines) == "Kopf\nL1 L2 Wasserstoff\nR1 R2 R3\nFuß");
  lines = {line("b", 520, 100, 40), line("c", 50, 130, 40), line("a", 50, 101, 40), line("d", 520, 131, 40)};
  sort_reading_order(lines);
  CHECK(Ocr::running_text(lines) == "a b c d");

  // links to files
  CHECK(parse_file_link("/uploads/a%20b.pdf#page=3")->name == "a b.pdf" && parse_file_link("attachments/x.pdf#page=3")->fragment == "page=3");
  for (const char* bad : {"/uploads/../x.pdf", "/uploads/%2e%2e%2fx.pdf", "/uploads/a%2Fb.pdf", "/uploads/a%5Cb.pdf", "https://x/uploads/a.pdf", "/uploads/", "/uploads/.x.pdf", "/uploads/a%00.pdf"})
    CHECK(!parse_file_link(bad));
  CHECK(doc_to_markdown(markdown_to_doc("[x](attachments/a.pdf#page=2)")).find("](attachments/a.pdf#page=2)") != std::string::npos);
  CHECK(markdown_to_doc("[x](attachments/a.pdf#page=2)").dump().find("/uploads/a.pdf#page=2") != std::string::npos);

  // which place in a PDF a card comes from
  auto source = [](const std::string& md, size_t card = 0) {
    const auto cards = extract_cards(markdown_to_doc(md));
    return card < cards.size() && cards[card].data.contains("source") ? cards[card].data["source"]["url"].get<std::string>() : std::string("-");
  };
  const std::string at = "[Seite 5](attachments/a.pdf#page=5&selection=1,2,3,4)", url = "/uploads/a.pdf#page=5&selection=1,2,3,4";
  CHECK(source("> Text\n>\n> " + at + "\n\nA >> B") == url);
  CHECK(source("> Text\n>\n> " + at + "\n\nKommentar\n\nA >> B\n\nListe >>\n\n- eins\n- zwei\n\nC >> D", 2) == url);
  CHECK(source("> Text\n>\n> " + at + "\n\nKommentar\n\nmehr Text\n\nA >> B") == "-");
  CHECK(source("> Text\n>\n> " + at + "\n\n# Neu\n\nA >> B") == "-");
  CHECK(source("A >> B\n\nC >> D\n\nQuelle: " + at) == url && source("A >> B\n\nC >> D\n\nQuelle: " + at, 1) == url);
  CHECK(source("PDF: " + at + "\n\nA >> B") == url && source("A >> B " + at) == url && source("A >> B\n\n[x](https://a.de/x.pdf#page=5)") == "-");

  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("synapse-pdf-" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "vault" / "attachments");
  for (const char* f : {"a b.pdf", "scan.pdf"}) std::ofstream(dir / "vault" / "attachments" / f) << "%PDF " << f;
  std::ofstream(dir / "vault" / "attachments" / "p.png") << "PNG";
  std::ofstream(dir / "vault" / "secret.pdf") << "%PDF";
  auto status_of = [](auto&& f) {
    try {
      f();
    } catch (const ServiceError& e) {
      return e.status;
    }
    return 200;
  };
  {
    NoteStore store((dir / "t.db").string());
    SemanticIndex semantic(store, nullptr);
    Vault vault(store, dir / "vault", [](int64_t) {}, [](int64_t) {});
    Service svc(store, semantic, vault);
    const int64_t lecture = svc.create_note_markdown("Vorlesung", "[Skript](/uploads/a%20b.pdf) ![Tafel](/uploads/p.png)", "Bio")["id"];

    PdfNotes notes(
        store, svc, [&](const std::string& n) { return n == "a b.pdf"; }, [](const std::string&) { return std::string("Skript"); });
    auto mark = [](int page, const std::string& selection, const std::string& text) {
      return json{{"pdf", "a b.pdf"}, {"lang", "de"}, {"page", page}, {"selection", selection}, {"text", text}, {"color", "green"}};
    };
    auto with = [&](int page, const std::string& selection, const json& more) {
      json j = mark(page, selection, "Text");
      if (more.is_object()) j.update(more);
      return j;
    };
    CHECK(notes.list("a b.pdf") == json({{"note_id", 0}, {"title", "Skript"}, {"items", json::array()}}));
    json first = mark(5, "3,0,4,10", "Der {{Kern}} >> speichert\ndie DNA"), second = mark(2, "10,0,11,2", "Zelle");
    second["comment"] = "wichtig :: ja\nzweite Zeile";
    json r = notes.add({{"pdf", "a b.pdf"}, {"lang", "de"}, {"items", {first, second, first}}});
    CHECK(r["items"].size() == 2 && r["items"][0]["page"] == 2 && r["items"][1]["color"] == "green");
    CHECK(r["items"][0]["comment"].get<std::string>().find("zweite Zeile") != std::string::npos);
    const int64_t id = r["note_id"];
    CHECK(svc.note_cards(id).empty());  // nothing in the PDF's text becomes a card
    CHECK(fs::exists(dir / "vault" / "Bio" / "Skript – Markierungen.md"));
    CHECK(svc.note_markdown(id).find("[Seite 5](attachments/a%20b.pdf#page=5&selection=3,0,4,10&color=green)") != std::string::npos);
    // the same after a round trip through the file
    svc.update_note_markdown(id, "Umbenannt", svc.note_markdown(id));
    CHECK(notes.list("a b.pdf") == r);

    // cards below their highlight, colour, comment, and removing it
    CHECK(notes.insert(with(5, "3,0,4,10", {{"note_id", 0}, {"cards", "Was speichert der Kern? >> DNA"}}))["note_id"] == id);
    CHECK(notes.list("a b.pdf")["items"][1]["cards"] == 1);
    CHECK(svc.note_cards(id)[0]["data"]["source"]["url"] == "/uploads/a%20b.pdf#page=5&selection=3,0,4,10&color=green");
    r = notes.change(with(5, "3,0,4,10", {{"color", "blue"}, {"comment", "neu"}}));
    CHECK(r["items"][1]["color"] == "blue" && r["items"][1]["comment"] == "neu" && r["items"][1]["cards"] == 1);
    r = notes.change(with(5, "3,0,4,10", {{"color", "blue"}, {"comment", ""}}));
    CHECK(r["items"][1]["comment"] == "" && r["items"][1]["cards"] == 1 && r["items"][0]["comment"] != "");
    const int64_t card = svc.note_cards(id)[0]["id"];
    r = notes.remove(mark(5, "3,0,4,10", ""));
    CHECK(r["items"].size() == 1 && svc.note_cards(id).size() == 1 && svc.note_cards(id)[0]["id"] == card);
    CHECK(svc.note_cards(id)[0]["data"].contains("source"));
    CHECK(status_of([&] { notes.remove(mark(5, "3,0,4,10", "")); }) == 404);

    // into another note
    notes.insert(with(3, "1,0,1,5", {{"note_id", lecture}}));
    notes.insert(with(3, "1,0,1,5", {{"note_id", lecture}, {"cards", "Ein {{Wort}}"}}));
    const std::string md = svc.note_markdown(lecture);
    CHECK(md.find("> Text") != std::string::npos && md.find("Quelle: [Skript, Seite 3](attachments/a%20b.pdf#page=3&selection=1,0,1,5&color=green)") != std::string::npos);
    CHECK(svc.note_cards(lecture)[0]["data"]["source"]["label"] == "Skript, Seite 3");
    CHECK(notes.list("a b.pdf")["items"].size() == 1);

    for (const json& bad : {with(0, "1,0,1,5", {}), with(3, "1,0,1", {}), with(3, "1,0,1,5&x=1", {}), with(3, "", {}), with(3, "1,0,1,5", {{"text", 5}}), with(3, "1,0,1,5", {{"text", " "}}), json(5)})
      CHECK(status_of([&] { notes.add({{"pdf", "a b.pdf"}, {"items", {bad}}}); }) == 400);
    CHECK(status_of([&] { notes.add({{"pdf", "../secret.pdf"}, {"items", {first}}}); }) == 404 && status_of([&] { notes.list("nope.pdf"); }) == 404);
    CHECK(status_of([&] { notes.insert(with(3, "1,0,1,5", {{"note_id", lecture}, {"cards", "nur Text"}})); }) == 400);
    CHECK(status_of([&] { notes.insert(with(3, "1,0,1,5", {{"note_id", 9999}})); }) == 404);

    // scans: what is waiting, what is refused, and where recognised text goes
    Scans scans(store, (dir / "t.ocr.db").string(), dir / "vault" / "attachments", dir / "no-model");
    PassageIndex index(store, semantic, (dir / "t.sources.db").string(), dir / "vault" / "attachments", [](const std::string& src) { return src == "/uploads/p.png" ? std::string("Tafelbild Osmose") : std::string(); });
    Ask ask(store, index, semantic, (dir / "t.chats.db").string(), &scans);
    std::string version;
    const json known = ask.sources()["pdfs"];
    for (const auto& p : known)
      if (p["name"] == "scan.pdf") version = p["version"];
    CHECK(!scans.knows("scan.pdf"));
    ask.set_pdf_text({{"name", "scan.pdf"}, {"version", version}, {"pages", {"", "Eine Seite mit richtigem Text darauf.", "7"}}});
    CHECK(scans.knows("scan.pdf"));
    auto waiting = [&] { return scans.pending(); };
    CHECK(waiting().size() == 2 && waiting()[0]["pages"] == json({1, 3}) && waiting()[1]["kind"] == "image");
    CHECK(scans.page("scan.pdf", 1)["state"] == "none");
    CHECK(scans.skip("scan.pdf", 3)["state"] == "empty" && scans.skip("p.png", 0)["state"] == "empty");
    CHECK(waiting().size() == 1 && waiting()[0]["pages"] == json::array({1}));
    fs::rename(dir / "vault" / "attachments" / "scan.pdf", dir / "vault" / "attachments" / "moved.pdf");
    CHECK(waiting().empty() && scans.page("moved.pdf", 3)["state"] == "empty");  // found again by its content
    fs::rename(dir / "vault" / "attachments" / "moved.pdf", dir / "vault" / "attachments" / "scan.pdf");
    const auto go_on = [] { return false; };
    CHECK(status_of([&] { scans.read("scan.pdf", 1, "1234", 2, 2, go_on); }) == 409);  // not installed
    CHECK(status_of([&] { scans.read("scan.pdf", 1, "123", 2, 2, go_on); }) == 400 && status_of([&] { scans.read("scan.pdf", 1, "", 100000, 0, go_on); }) == 400);
    CHECK(status_of([&] { scans.read("scan.pdf", 0, "1234", 2, 2, go_on); }) == 400 && status_of([&] { scans.read("p.png", 1, "1234", 2, 2, go_on); }) == 400);
    for (const char* f : {"../secret.pdf", "nope.pdf", "", ".", "t.db"}) CHECK(status_of([&] { scans.page(f, 1); }) == 404);
    CHECK(index.set_page_text("scan.pdf", 1, "Photosynthese findet in den Chloroplasten statt.") && !index.set_page_text("scan.pdf", 9, "Photosynthese findet in den Chloroplasten statt."));
    auto hit = ask.search({{"question", "Photosynthese"}})["passages"];
    CHECK(hit.size() == 1 && hit[0]["page"] == 1);
    const json all = ask.sources();
    for (const auto& p : all["pdfs"])
      if (p["name"] == "scan.pdf") CHECK(p["empty_pages"] == 1 && p["status"] == "ok");
    for (int i = 0; i < 100 && index.pending().notes; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    hit = ask.search({{"question", "Osmose"}})["passages"];
    CHECK(hit.size() == 1 && hit[0]["note_id"] == lecture && hit[0]["anchor"] == "/uploads/p.png");
  }
  fs::remove_all(dir);
}

int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--sync") {
    failures = test_sync(true, kSchema6);
    std::cout << (failures ? "sync tests failed\n" : "sync tests passed\n");
    return failures ? 1 : 0;
  }
  if (argc > 1 && std::string(argv[1]) == "--security") {
    failures = test_security();
    std::cout << (failures ? "security tests failed\n" : "security tests passed\n");
    return failures ? 1 : 0;
  }
  failures += test_security();
  test_pdf();
  test_canvas();
  test_shares();
  test_headers();
  test_offline();
  test_update_signature();
  test_busy_database();
  test_backups();
  test_ai_key_stays_with_its_address();
  test_ids_are_not_given_twice();
  test_closed_folder();
  test_bulk_import();
#if !defined(_WIN32)
  test_full_disk();
#endif
  test_app_files_and_progress();
  test_ai_problems();
  test_hostile_input();
  test_templates();
  test_daily_notes();
  test_mock_exams();
  test_passages();
  test_ask();
  test_highlights();
  test_brain_and_wiki();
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
  test_similar_notes();
  test_vault_scopes();
  test_history();
  failures += test_sync(false, kSchema6);
  if (failures) {
    std::cerr << failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "all tests passed\n";
}
