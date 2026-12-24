// Device sync: the encrypted connection, merging, and two real servers that exchange everything.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>

#include <httplib.h>

#include "content.hpp"
#include "markdown.hpp"
#include "secrets.hpp"
#include "server.hpp"
#include "service.hpp"
#include "sha256.hpp"
#include "shares.hpp"
#include "sync_canvas.hpp"
#include "sync_apply.hpp"
#include "sync_merge.hpp"
#include "sync_net.hpp"
#include "sync_noise.hpp"
#include "sync_store.hpp"
#include "test_sync.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK(" #cond ") failed\n"; \
      ++failures;                                                                \
    }                                                                            \
  } while (0)

template <class F>
bool refuses(F f) {
  try {
    f();
    return false;
  } catch (const std::exception&) {
    return true;
  }
}

std::string unhex(const std::string& h) {
  std::string out;
  for (size_t i = 0; i + 1 < h.size(); i += 2) out += static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16));
  return out;
}

// ---- encryption -------------------------------------------------------------------------------

struct Vector {
  noise::Handshake::Pattern pattern;
  const char* hash;
  std::vector<const char*> sealed;
};

// From the public "cacophony" test vectors for Noise.
void test_noise_vectors() {
  const std::vector<Vector> vectors = {
      {noise::Handshake::IK,
       "1c8fa891cb414fedba6daa7c6f4ae0a6d98e5f9768cc9cecd27e805614943ee9c8a1b27fbfb76dc197255c8aa69f6b4285c423840b8bedf45e652ca64f797d81",
       {"ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c7944ba83a447b38c83e327ad936929812f624884847b7831e95e197b2f797088efdd2f88f1db7e1fb0e99c64419097af91cee64e470f4b6fcd9298ce0b56fe20f86e13bf70439c538e3602a7127af71a29cc",
        "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088439f069b267a06b3de3ecb1043bcb098e9af91d9c64748d998c7b47890871571",
        "cd54383060e7a28434cca27fb1cc524cfbabeb18181589df219d07", "a856d3bf0246bfc476c655009cd1ed677b8dcc5b349ae8ef2a05f2",
        "49063084b2c51f098337cb8a13739ac848f907e67cfb2cc8a8b60586467aa02fc7", "8b9709d23b47e4639df7678d7a21741eba4ef1e9c60383001c7435549c20f9d56f30e935d3"}},
      {noise::Handshake::XX,
       "8cf47d7b3cb5804c0109d48e8bcdbee2cbb65687d8ea2c92994ca361fb86151ad93627b98936cbb32de56e8abb21def3925011ac3e35db9cbeea73ab9a4392c2",
       {"ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c79444c756477696720766f6e204d69736573",
        "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088430505b6745ce64a5f33f0e8e3b83f11ce8802bca507f4f2d8b564dbe277e1966116e132faa2dfd70b8b077b9f94b913df5056ae1319469b824a98d54bbaa82c325595587064f978c4b6d104f7596e6f",
        "99579e1c1ee15e422a57ddd6b16d37087b17558e8369c18991b4b2ca3a824abf904cdcf5458b5431a75af034ca9e9b982de039eaaf156775e2d580cd4e5ebae89c3f8cb2594b556d8a8169",
        "fc56eea290b3f3a21aac0c70cd5787b5ee99be37d2f4d751329b55", "bb31c9da10d5639a4cdb88a12f5c61de41bbc7df09bf75d94f8184fe4157f5c68f",
        "f6199cadb152fb27f82be0a0891ec76a33598ae92a46cab2fb5a8ed5bf48b7f267f8370af7"}}};
  const std::vector<std::string> texts = {"4c756477696720766f6e204d69736573", "4d757272617920526f746862617264", "462e20412e20486179656b",
                                          "4361726c204d656e676572", "4a65616e2d426170746973746520536179", "457567656e2042f6686d20766f6e2042617765726b"};
  const auto is = noise::key_pair_of(unhex("e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1"));
  const auto rs = noise::key_pair_of(unhex("4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893"));
  CHECK(rs.open == unhex("31e0303fd6418d2f8c0e78b91f22e8caed0fbe48656dcf4767e4834f701b8f62"));
  for (const auto& v : vectors) {
    noise::Handshake a(v.pattern, true, "John Galt", is, v.pattern == noise::Handshake::IK ? rs.open : ""), b(v.pattern, false, "John Galt", rs);
    a.set_ephemeral(noise::key_pair_of(unhex("893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a")));
    b.set_ephemeral(noise::key_pair_of(unhex("bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b")));
    noise::Cipher a_out, a_in, b_out, b_in;
    for (size_t i = 0; i < texts.size(); ++i) {
      const std::string text = unhex(texts[i]);
      const bool first = i % 2 == 0;
      std::string sealed, got;
      if (!a.done()) {
        sealed = (first ? a : b).write(text);
        got = (first ? b : a).read(sealed);
        if (a.done()) a_out = a.sender(), a_in = a.receiver(), b_out = b.sender(), b_in = b.receiver();
      } else {
        sealed = (first ? a_out : b_out).seal(text);
        got = (first ? b_in : a_in).open(sealed);
      }
      CHECK(sealed == unhex(v.sealed[i]));
      CHECK(got == text);
    }
    CHECK(a.hash() == unhex(v.hash) && b.hash() == a.hash());
    CHECK(a.remote() == rs.open && b.remote() == is.open);
  }
}

void test_noise_attacks() {
  const auto a = noise::new_key_pair(), b = noise::new_key_pair(), m = noise::new_key_pair();
  using H = noise::Handshake;
  // every changed or missing byte is noticed
  {
    H i(H::IK, true, "p", a, b.open);
    const std::string first = i.write("hello");
    for (size_t at = 0; at < first.size(); at += 7) {
      std::string broken = first;
      broken[at] = static_cast<char>(broken[at] ^ 1);
      H r(H::IK, false, "p", b);
      CHECK(refuses([&] { r.read(broken); }));
      H cut(H::IK, false, "p", b);
      CHECK(refuses([&] { cut.read(first.substr(0, at)); }));
    }
    H other(H::IK, false, "p", m), purpose(H::IK, false, "q", b);
    CHECK(refuses([&] { other.read(first); }));    // meant for somebody else
    CHECK(refuses([&] { purpose.read(first); }));  // or for something else
    // the answer of somebody without the key of b
    H fake(H::IK, false, "p", m);
    CHECK(refuses([&] { i.read(std::string(48, 'x')); }));
    CHECK(refuses([&] { i.write(); }));  // not our turn
  }
  // a replayed first message opens nothing for whoever replays it
  {
    H i(H::IK, true, "p", a, b.open);
    const std::string first = i.write();
    H r1(H::IK, false, "p", b), r2(H::IK, false, "p", b);
    r1.read(first), r2.read(first);
    i.read(r1.write());
    r2.write();
    auto out = i.sender(), in = r2.receiver();
    CHECK(refuses([&] { in.open(out.seal("x")); }));
  }
  // a public key that makes the shared secret known
  {
    H r(H::XX, false, "p", b);
    r.read(std::string(32, '\0'));
    CHECK(refuses([&] { r.write(); }));
  }
  // messages: repeated, swapped, left out, sent back, cut off
  {
    H i(H::XX, true, "p", a), r(H::XX, false, "p", b);
    r.read(i.write()), i.read(r.write()), r.read(i.write());
    auto out = i.sender(), in = r.receiver(), back = i.receiver();
    const std::string one = out.seal("one"), two = out.seal("two");
    CHECK(refuses([&] { in.open(two); }));
    CHECK(refuses([&] { back.open(one); }));
    CHECK(in.open(one) == "one");
    CHECK(refuses([&] { in.open(one); }));
    CHECK(in.open(two) == "two");

    const std::string big(200'000, 'z');
    for (const std::string& text : {std::string(), std::string("short"), big, std::string(65519, 'e')}) {
      auto o = out, n = in;
      const std::string sealed = noise::seal_long(o, text);
      CHECK(noise::open_long(n, sealed, 1 << 20) == text);
    }
    auto o = out;
    const std::string sealed = noise::seal_long(o, big);
    for (size_t cut : {size_t{0}, size_t{10}, size_t{24}, size_t{24 + 65535}, sealed.size() - 1}) {
      auto n = in;
      CHECK(refuses([&] { noise::open_long(n, sealed.substr(0, cut), 1 << 20); }));
    }
    auto n = in, n2 = in, n3 = in;
    CHECK(refuses([&] { noise::open_long(n, sealed, 1000); }));  // larger than allowed
    CHECK(refuses([&] { noise::open_long(n2, sealed + "x", 1 << 20); }));
    std::string swapped = sealed.substr(0, 24) + sealed.substr(24 + 65535, 65535) + sealed.substr(24, 65535) + sealed.substr(24 + 2 * 65535);
    CHECK(refuses([&] { noise::open_long(n3, swapped, 1 << 20); }));
  }
}

// ---- merging --------------------------------------------------------------------------------------

json p(const std::string& t) { return {{"type", "paragraph"}, {"content", json::array({json{{"type", "text"}, {"text", t}}})}}; }
json node(const std::string& type, std::vector<json> content) { return {{"type", type}, {"content", content}}; }
json doc(std::vector<json> blocks) { return node("doc", std::move(blocks)); }
json li(std::vector<json> c) { return node("listItem", std::move(c)); }

std::string merged(const json& b, const json& l, const json& r, int conflicts = 0) {
  const auto m = merge::documents(b, l, r, true);
  if (!m) return "unsure";
  CHECK(m->conflicts == conflicts);
  CHECK(merge::count_conflicts(m->doc) == conflicts);
  check_doc(m->doc);
  std::string t = plain_text(m->doc);
  std::replace(t.begin(), t.end(), '\n', '|');
  return t;
}

void test_merge() {
  const json b = doc({p("eins"), p("zwei"), p("drei")});
  CHECK(merged(b, b, b) == "eins|zwei|drei");
  CHECK(merged(b, doc({p("eins A"), p("zwei"), p("drei")}), b) == "eins A|zwei|drei");
  CHECK(merged(b, doc({p("eins A"), p("zwei"), p("drei")}), doc({p("eins"), p("zwei"), p("drei B")})) == "eins A|zwei|drei B");
  // neighbours
  CHECK(merged(b, doc({p("eins A"), p("zwei"), p("drei")}), doc({p("eins"), p("zwei B"), p("drei")})) == "eins A|zwei B|drei");
  // edited here, something new right behind it there
  CHECK(merged(b, doc({p("eins"), p("zwei A"), p("drei")}), doc({p("eins"), p("zwei"), p("neu"), p("drei")})) == "eins|zwei A|neu|drei");
  // both wrote at the end
  CHECK(merged(b, doc({p("eins"), p("zwei"), p("drei"), p("von A")}), doc({p("eins"), p("zwei"), p("drei"), p("von B")})) == "eins|zwei|drei|von A|von B");
  // the same new block at two places
  CHECK(merged(b, doc({p("neu"), p("eins"), p("zwei"), p("drei")}), doc({p("eins"), p("zwei"), p("drei"), p("neu"), p("von B")})) == "neu|eins|zwei|drei|von B");
  // deleted here, changed there: the text stays
  CHECK(merged(b, doc({p("eins"), p("drei")}), doc({p("eins"), p("zwei B"), p("drei")})) == "eins|zwei B|drei");
  CHECK(merged(b, doc({p("eins"), p("drei")}), doc({p("eins"), p("zwei"), p("drei B")})) == "eins|drei B");
  // the same block on both
  CHECK(merged(b, doc({p("eins"), p("zwei A"), p("drei")}), doc({p("eins"), p("zwei B"), p("drei")}), 1) == "eins|zwei A|zwei B|drei");
  CHECK(merged(b, doc({p("eins"), p("zwei C"), p("drei")}), doc({p("eins"), p("zwei C"), p("drei")})) == "eins|zwei C|drei");
  // most of a longer note: two notes are clearer
  CHECK(merged(b, doc({p("eins A"), p("zwei A"), p("drei A")}), doc({p("eins B"), p("zwei B"), p("drei B")})) == "unsure");

  // inside a list, also nested; a conflict stays inside its item
  const auto list = [](std::vector<json> items) { return node("bulletList", std::move(items)); };
  const json lb = doc({list({li({p("a")}), li({p("b"), list({li({p("b1")}), li({p("b2")})})})})});
  CHECK(merged(lb, doc({list({li({p("a L")}), li({p("b"), list({li({p("b1")}), li({p("b2")})})})})}),
               doc({list({li({p("a")}), li({p("b"), list({li({p("b1")}), li({p("b2 R")}), li({p("b3")})})})})})) == "a L|b|b1|b2 R|b3");
  CHECK(merged(lb, doc({list({li({p("a L")}), li({p("b"), list({li({p("b1")}), li({p("b2")})})})})}),
               doc({list({li({p("a R")}), li({p("b"), list({li({p("b1")}), li({p("b2")})})})})}), 1) == "a L|a R|b|b1|b2");

  // what the editor writes out and an import leaves away is no change
  const auto heading = [](const char* t, json attrs) { return json{{"type", "heading"}, {"attrs", attrs}, {"content", {{{"type", "text"}, {"text", t}}}}}; };
  CHECK(merge::same(heading("x", {{"level", 2}}), heading("x", {{"level", 2}, {"textAlign", nullptr}})));
  CHECK(merged(doc({heading("Titel", {{"level", 1}})}), doc({heading("Titel", {{"level", 2}})}), doc({heading("Titel neu", {{"level", 1}, {"id", nullptr}})})) == "Titel neu");

  // tables: different rows are merged, the same row makes the whole table a conflict
  const auto row = [](const char* x, const char* y) { return node("tableRow", {node("tableCell", {p(x)}), node("tableCell", {p(y)})}); };
  const json tb = doc({node("table", {row("a", "b"), row("c", "d")})});
  CHECK(merged(tb, doc({node("table", {row("a L", "b"), row("c", "d")})}), doc({node("table", {row("a", "b"), row("c", "d R"), row("e", "f")})})).find("a L") != std::string::npos);
  merged(tb, doc({node("table", {row("a L", "b"), row("c", "d")})}), doc({node("table", {row("a R", "b"), row("c", "d")})}), 1);

  // databases: cell by cell
  std::string kind = "text";
  const auto db = [&](json rows, json title = "T") {
    return json{{"type", "database"}, {"attrs", {{"id", "d"}, {"title", title}, {"rows", rows}, {"views", json::array()},
                {"properties", json::array({json{{"id", "n"}, {"name", "Name"}, {"type", kind}}, json{{"id", "s"}, {"name", "Stand"}, {"type", "select"}, {"options", json::array()}}})}}}};
  };
  const auto r = [](const char* id, json n, json s) { return json{{"id", id}, {"cells", {{"n", n}, {"s", s}}}}; };
  const json d0 = doc({db(json::array({r("1", "x", "o1"), r("2", "y", "o1")}))});
  const json d1 = doc({db(json::array({r("1", "x L", "o1"), r("2", "y", "o1"), r("3", "neu L", nullptr)}), "T L")});
  const json d2 = doc({db(json::array({r("1", "x", "o2"), r("2", "y R", "o1"), r("4", "neu R", nullptr)}))});
  const auto m = merge::documents(d0, d1, d2, true);
  CHECK(m && m->conflicts == 0);
  if (m) {
    const json a = m->doc["content"][0]["attrs"];
    CHECK(a["title"] == "T L" && a["rows"].size() == 4);
    CHECK(a["rows"][0] == r("1", "x L", "o2") && a["rows"][1] == r("2", "y R", "o1"));
  }
  const auto both = merge::documents(d0, doc({db(json::array({r("1", "x L", "o2"), r("2", "y", "o1")}))}), doc({db(json::array({r("1", "x R", "o3")}))}), true);
  CHECK(both && both->doc["content"][0]["attrs"]["rows"] == json::array({r("1", "x L / x R", "o3")}));

  // the name of an entry is text, too
  kind = "title";
  const auto names = merge::documents(doc({db(json::array({r("1", "x", "o1")}))}), doc({db(json::array({r("1", "x L", "o1")}))}), doc({db(json::array({r("1", "x R", "o1")}))}), true);
  CHECK(names && names->doc["content"][0]["attrs"]["rows"][0] == r("1", "x L / x R", "o1"));

  // another database in the place of the first is no change to it: both stay
  json first = db(json::array({r("1", "x", "o1")})), named = first, second = db(json::array({r("9", "z", "o1")}), "S");
  named["attrs"]["title"] = "T L";
  second["attrs"]["id"] = "e";
  const auto swapped = merge::documents(doc({p("a"), first, p("b")}), doc({p("a"), named, p("b")}), doc({p("a"), second, p("b")}), true);
  CHECK(swapped && swapped->doc["content"].size() == 4);

  // odd input must not throw anything unexpected
  for (const json& odd : {json(), json(3), json::object(), json{{"content", 3}}, json{{"content", {1, "x", nullptr}}}, doc({json{{"type", 7}}, json{{"attrs", "x"}}})})
    merge::documents(b, odd, doc({p("eins"), json{{"type", "database"}, {"attrs", {{"rows", 5}}}}}), false);
}

// ---- input from the other device ------------------------------------------------------------------------

void test_sync_input() {
  const std::string uid(32, 'a'), key = "note:" + uid;
  const json good = {{"title", "T"}, {"folder", "A/B"}, {"content", doc({p("x")}).dump()}, {"created", 5}, {"updated", 9}};
  CHECK(SyncApply::clean(key, good) == good);
  CHECK(SyncApply::clean(key, nullptr).is_null());
  auto with = [&](const char* k, json v) { json j = good; j[k] = std::move(v); return j; };
  CHECK(SyncApply::clean(key, with("folder", "../../etc/.ssh/x"))["folder"] == "etc/ssh/x");
  CHECK(SyncApply::clean(key, with("updated", int64_t{9'000'000'000'000'000}))["updated"] <= now_ms());
  for (const auto& [k, v] : std::vector<std::pair<const char*, json>>{{"title", 3}, {"title", std::string(1001, 'x')}, {"title", std::string("a\0b", 3)}, {"content", "text"},
           {"content", "{\"type\":\"doc\",\"content\":[{\"type\":\"text\",\"text\":5}]}"}, {"content", std::string(300, '[') + std::string(300, ']')},
           {"updated", "x"}, {"updated", UINT64_MAX}, {"folder", nullptr}, {"title", "\xff"}})
    CHECK(refuses([&, k = k, v = v] { SyncApply::clean(key, with(k, v)); }));
  for (const std::string& k : {std::string("note:x"), std::string("note:") + std::string(32, 'A'), std::string("note:../../x"), std::string("chat:") + uid, std::string(), std::string("card:") + uid,
                               std::string("meta:../x"), std::string("meta:.git"), std::string("exam:") + uid + "0"})
    CHECK(refuses([&] { split_key(k); }));
  const json state = {{"state", 2}, {"stability", 3.5}, {"difficulty", 5.0}, {"due", 100}, {"last_review", 50}, {"reps", 2}, {"lapses", 0}};
  const std::string card = "card:" + uid + "/basic:x";
  CHECK(SyncApply::clean(card, {{"reviews", {{7, 3}, {5, 1}, {7, 3}}}, {"state", state}})["reviews"] == json::array({{5, 1}, {7, 3}}));
  for (const json& bad : {json{{"reviews", {{1, 9}}}, {"state", state}}, json{{"reviews", {{-1, 3}}}, {"state", state}}, json{{"reviews", 3}, {"state", state}}, json{{"reviews", json::array()}}, json(5)})
    CHECK(refuses([&] { SyncApply::clean(card, bad); }));
  for (const char* n : {"a.png", "0123456789abcdef.pdf", "Mein Bild.JPG", "ä.webp"}) CHECK(is_file_name(n));
  for (const char* n : {"", ".png", "../a.png", "a/b.png", "a\\b.png", "a.svg", "a.html", "a.png.exe", "con.png", "LPT1.png", "a:b.png", "a.png "}) CHECK(!is_file_name(n));

  CHECK(net::clean_url(" 192.168.1.20:47111/ ") == "http://192.168.1.20:47111");
  CHECK(net::clean_url("notes.example.com") == "https://notes.example.com");
  CHECK(net::clean_url("HTTPS://notes.example.com/synapse/") == "https://notes.example.com/synapse");
  CHECK(net::clean_url("laptop:8080") == "http://laptop:8080");
  for (const char* u : {"", "  ", "file:///etc/passwd", "http://user:pw@host", "http://a b", "http://x/?q", "http://", "a\nb"}) CHECK(refuses([&] { net::clean_url(u); }));
}

json card(const std::string& id, const std::string& text, int x = 0) { return {{"id", id}, {"type", "text"}, {"text", text}, {"x", x}, {"y", 0}, {"width", 200}, {"height", 60}}; }
json arrow(const std::string& id, const std::string& from, const std::string& to) { return {{"id", id}, {"fromNode", from}, {"toNode", to}}; }
std::string board(const std::vector<json>& nodes, const std::vector<json>& edges = {}) { return json{{"nodes", nodes}, {"edges", edges}}.dump(); }

void test_merge_canvas() {
  const auto merged = [](const std::string& b, const std::string& l, const std::string& r, bool conflict = false, bool newer = false) {
    const auto m = sync_canvas::merge(b, l, r, newer);
    CHECK(m && m->conflict == conflict);
    return m ? json::parse(m->text) : json();
  };
  const std::string base = board({card("a", "eins"), card("b", "zwei")});
  // one moves a card, the other one writes in it and adds one
  json m = merged(base, board({card("a", "eins", 500), card("b", "zwei")}), board({card("a", "eins mehr"), card("b", "zwei"), card("c", "drei")}));
  CHECK(m["nodes"].size() == 3 && m["nodes"][0]["x"] == 500 && m["nodes"][0]["text"] == "eins mehr" && m["nodes"][2]["text"] == "drei");
  // both moved it: the newer place
  m = merged(base, board({card("a", "eins", 1), card("b", "zwei")}), board({card("a", "eins", 2), card("b", "zwei")}), false, true);
  CHECK(m["nodes"][0]["x"] == 2);
  // both wrote in the same card
  m = merged(base, board({card("a", "hier"), card("b", "zwei")}), board({card("a", "dort"), card("b", "zwei")}), true);
  CHECK(m["nodes"][0]["text"] == "hier");
  // deleted here: goes if unchanged there, stays if changed
  CHECK(merged(base, board({card("b", "zwei")}), base)["nodes"].size() == 1);
  CHECK(merged(base, board({card("b", "zwei")}), board({card("a", "eins neu"), card("b", "zwei")}))["nodes"].size() == 2);
  // a new arrow to a card that was deleted on the other side
  CHECK(merged(base, board({card("b", "zwei")}), board({card("a", "eins"), card("b", "zwei")}, {arrow("e", "a", "b")}))["nodes"].size() == 2);
  // nothing to tell the cards apart by
  CHECK(!sync_canvas::merge(base, board({card("a", "x"), card("a", "y")}), base, false));
  CHECK(!sync_canvas::merge("[]", base, base, false));

  CHECK(sync_canvas::is_path("Uni/Plan.canvas") && sync_canvas::is_path("Plan (B).canvas"));
  for (const char* bad : {"", ".canvas", "../x.canvas", "/x.canvas", "a//x.canvas", ".trash/x.canvas", "attachments/x.canvas", "node_modules/x.canvas", "x.md", "x.canvas/", "a:b.canvas", "x\\y.canvas", "\xff.canvas"})
    CHECK(!sync_canvas::is_path(bad));

  const std::string shown = board({{{"id", "p"}, {"type", "file"}, {"file", "attachments/a b.png"}}, card("t", "![](attachments/a%20b.png) und ![[attachments/c.png|30]]")});
  CHECK((sync_canvas::files(shown) == std::vector<std::string>{"a b.png", "c.png"}));
  const json now = json::parse(sync_canvas::rename_files(shown, [](const std::string& n) { return n == "a b.png" ? "neu.png" : n; }));
  CHECK(now["nodes"][0]["file"] == "attachments/neu.png" && now["nodes"][1]["text"] == "![](attachments/neu.png) und ![[attachments/c.png|30]]");
}

// A published page belongs to its note, also if the note gets the id of the partner.
void test_uid_follows() {
  std::string uid = "old";
  Shares shares(":memory:", [&](int64_t) { return uid; }, [&](const std::string& u) { return u == uid ? 1 : 0; });
  shares.set_enabled(true);
  shares.publish({{"note_id", 1}, {"title", "T"}, {"html", "<!doctype html><title>T</title>"}, {"version", 1}});
  uid = "new";
  CHECK(shares.list()[0]["note_id"].is_null());
  shares.follow_uid("old", "new");
  CHECK(shares.list()[0]["note_id"] == 1);
}

// ---- two real servers -------------------------------------------------------------------------------------

struct Device {
  fs::path dir;
  std::string name;
  std::unique_ptr<SynapseServer> server;
  std::thread thread;
  int port = 0, lan = 0;
  bool gone_is_fine = false;  // a round may delete a note between two calls of the test

  Device(const fs::path& root, std::string n) : dir(root / n), name(std::move(n)) {
    fs::create_directories(dir);
    start();
  }
  ~Device() { stop(); }
  void start() {
    ServerOptions o;
    o.port = 0;
    o.lan_port = 0;
    o.default_vault = dir / "vault";
    o.settings_file = dir / "config" / "settings.json";
    o.desktop = true;
    server = std::make_unique<SynapseServer>(o);
    thread = std::thread([this] { server->run(); });
    port = server->wait_until_ready();
    lan = call("PUT", "/api/access", {{"lan", true}})["lan"]["port"];
    CHECK(port > 0 && lan > 0);
  }
  void stop() {
    if (!server) return;
    server->stop();
    thread.join();
    server.reset();
  }
  std::string db() const { return (dir / "vault" / ".synapse" / "synapse.db").string(); }

  json call(const std::string& method, const std::string& path, const json& body = nullptr, int* status = nullptr) {
    httplib::Client c("127.0.0.1", port);
    c.set_read_timeout(60);
    const std::string text = body.is_null() ? "" : body.dump();
    auto r = method == "GET" ? c.Get(path) : method == "DELETE" ? c.Delete(path) : method == "PUT" ? c.Put(path, text, "application/json") : c.Post(path, text, "application/json");
    if (status) *status = r ? r->status : 0;
    if (!r || r->status >= 400) {
      if (!status && !(gone_is_fine && r && r->status == 404)) std::cerr << name << " " << method << " " << path << " → " << (r ? std::to_string(r->status) + " " + r->body : "no answer") << "\n", ++failures;
      return r ? json::parse(r->body, nullptr, false) : json();
    }
    return json::parse(r->body, nullptr, false);
  }
  json peer() {
    const json list = call("GET", "/api/peers")["peers"];
    return list.empty() ? json(nullptr) : list[0];
  }
  int64_t note(const std::string& title, const json& d, const std::string& folder = "") {
    return call("POST", "/api/notes", {{"title", title}, {"content", d.dump()}, {"folder", folder}})["id"];
  }
  json find(const std::string& title) {
    for (const auto& n : call("GET", "/api/notes"))
      if (n["title"] == title) return n;
    return nullptr;
  }
  json content(int64_t id) {
    const json n = call("GET", "/api/notes/" + std::to_string(id));
    return n.contains("content") ? parse_content(n["content"]) : json{{"type", "doc"}, {"content", json::array()}};
  }
  std::string text(const std::string& title) {
    const json n = find(title);
    return n.is_null() ? "(none)" : plain_text(content(n["id"]));
  }
  void write(int64_t id, const json& d) { call("PUT", "/api/notes/" + std::to_string(id), {{"content", d.dump()}}); }
};

bool wait_for(const std::function<bool()>& f, int ms = 20'000) {
  for (int i = 0; i < ms / 20; ++i) {
    if (f()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

bool pair(Device& a, Device& b, const std::string& address) {
  const auto partners = [](Device& d) { return d.call("GET", "/api/peers")["peers"].size(); };
  const size_t before = partners(b);
  b.call("POST", "/api/peers/listen", {{"on", true}});
  const json here = a.call("POST", "/api/peers/connect", {{"address", address}})["pairing"];
  const json there = b.call("GET", "/api/peers")["pairing"];
  CHECK(here["state"] == "compare" && there["state"] == "compare");
  CHECK(here["number"].get<std::string>().size() == 7 && here["number"] == there["number"]);
  a.call("POST", "/api/peers/confirm", {{"same", true}});
  CHECK(partners(a) == 0 && partners(b) == before);  // one yes is not enough
  b.call("POST", "/api/peers/confirm", {{"same", true}});
  return wait_for([&] { return partners(a) == 1 && partners(b) == before + 1; });
}

// One round, started by `a`; the state afterwards.
std::string sync(Device& a, const char* what = "sync", json body = json::object()) {
  const json before = a.peer();
  const std::string url = "/api/peers/" + before["id"].get<std::string>() + "/" + what;
  // a round that runs already may have looked before our change: wait for it first
  wait_for([&] { return a.peer()["state"] != "syncing"; }, 60'000);
  a.call("POST", url, body);
  std::string state;
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  wait_for([&] { return (state = a.peer()["state"]) != "syncing"; }, 60'000);
  return state;
}

// Everything that has to be the same on both sides.
json everything(const std::string& db) {
  NoteStore store(db);
  SyncStore s(store, [&] {
    Db raw(db);
    Stmt q(raw, "SELECT value FROM sync_state WHERE name = 'device'");
    q.step();
    return q.col_text(0);
  }());
  json out = json::object();
  std::set<std::string> cards;
  for (const auto kind : {SyncStore::Kind::Notes, SyncStore::Kind::Rest})
    for (const auto& c : s.changes(kind, 0, INT64_MAX, INT32_MAX)) {
      json v = s.read(c.key).value;
      if (v.is_null()) continue;
      if (c.key.rfind("note:", 0) == 0) v.erase("created"), v.erase("updated");
      if (c.key.rfind("card:", 0) == 0) v["state"].erase("due");
      out[c.key] = v;
    }
  for (const auto& u : store.unlike()) out["unlike:" + u.a + "/" + u.b] = {u.active, u.at};
  return out;
}

void test_two_devices(const fs::path& root) {
  Device a(root, "a"), b(root, "b");
  // --- who may call what ---
  {
    httplib::Client c("127.0.0.1", b.lan);
    auto r = c.Get("/api/peers");
    CHECK(r && r->status == 401);
    // a paired phone reads notes, but neither syncs nor manages partners
    const std::string code = b.call("POST", "/api/access/pair", json::object())["code"];
    auto paired = c.Post("/api/auth/pair", json{{"code", code}, {"name", "Phone"}}.dump(), "application/json");
    const std::string cookie = paired->get_header_value("Set-Cookie").substr(0, paired->get_header_value("Set-Cookie").find(';'));
    const httplib::Headers phone{{"Cookie", cookie}};
    CHECK(c.Get("/api/notes", phone)->status == 200);
    CHECK(c.Get("/api/peers", phone)->status == 403);
    CHECK(c.Get("/api/peers/conflicts", phone)->status == 403);
    CHECK(c.Post("/api/peers/listen", phone, "{}", "application/json")->status == 403);
    httplib::Headers box = phone;
    box.emplace("X-Synapse-Session", std::string(32, '0'));
    CHECK(c.Post("/api/sync/box", box, "x", "application/octet-stream")->status == 403);
    CHECK(c.Post("/api/sync/open", phone, "x", "application/octet-stream")->status == 403);
    CHECK(c.Post("/api/sync/open", phone, std::string(20'000, 'x'), "application/octet-stream")->status == 413);
    CHECK(c.Post("/api/sync/pair", R"({"step":1,"data":"AAAA"})", "application/json")->status == 409);  // nobody asked for it
    httplib::Headers web{{"Origin", "http://evil.example"}};
    CHECK(c.Post("/api/sync/pair", web, "{}", "application/json")->status == 403);
  }
  int status = 0;
  json r = a.call("POST", "/api/peers/connect", {{"address", "127.0.0.1:" + std::to_string(b.lan)}}, &status);
  CHECK(status == 409 && r["error"] == "not_listening");
  a.call("POST", "/api/peers/connect", {{"address", "127.0.0.1:1"}}, &status);
  CHECK(status == 502);
  a.call("POST", "/api/peers/connect", {{"address", "javascript:alert(1)"}}, &status);
  CHECK(status == 400);
  // connecting to oneself
  a.call("POST", "/api/peers/listen", {{"on", true}});
  a.call("POST", "/api/peers/connect", {{"address", "127.0.0.1:" + std::to_string(a.lan)}}, &status);
  CHECK(status == 409 || status == 502);
  a.call("POST", "/api/peers/listen", {{"on", false}});
  // "not the same number"
  b.call("POST", "/api/peers/listen", {{"on", true}});
  a.call("POST", "/api/peers/connect", {{"address", "127.0.0.1:" + std::to_string(b.lan)}});
  b.call("POST", "/api/peers/confirm", {{"same", false}});
  a.call("POST", "/api/peers/confirm", {{"same", true}});
  CHECK(wait_for([&] { return a.call("GET", "/api/peers")["pairing"]["state"] == "failed"; }));
  CHECK(a.peer().is_null() && b.peer().is_null());

  // --- first exchange ---
  const int64_t only_a = a.note("Nur A", doc({p("Text A"), p("Frage >> Antwort")}), "Bio");
  b.note("Nur B", doc({p("Text B")}), "Chemie/Organik");
  a.note("Gleich", doc({p("selber Text"), p("K1 >> x")}));
  b.note("Gleich", doc({p("selber Text"), p("K1 >> x")}));
  a.note("Verschieden", doc({p("so bei A")}));
  b.note("Verschieden", doc({p("anders bei B")}));
  a.call("POST", "/api/folders", {{"path", "Leer/Unten"}});
  a.call("PUT", "/api/folders/meta", {{"path", "Bio"}, {"color", "green"}, {"icon", "B"}});
  a.call("POST", "/api/exams", {{"name", "Klausur"}, {"date", "2031-02-03"}, {"note_ids", {only_a}}});
  for (Device* d : {&a, &b}) {
    const int64_t id = d->call("GET", "/api/notes/" + std::to_string(d->find("Gleich")["id"].get<int64_t>()) + "/cards")[0]["id"];
    d->call("POST", "/api/cards/" + std::to_string(id) + "/review", {{"rating", 3}});
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  // a picture on each side; the same name with other contents
  for (Device* d : {&a, &b}) {
    std::ofstream(d->dir / "vault" / "attachments" / "bild.png", std::ios::binary) << "PNG" << d->name << std::string(100, d->name[0]);
    d->note("Bild " + d->name, doc({json{{"type", "image"}, {"attrs", {{"src", "/uploads/bild.png"}, {"alt", ""}}}}}));
  }
  std::ofstream(a.dir / "vault" / "attachments" / "gross.pdf", std::ios::binary) << std::string(7'000'000, 'q');
  a.note("PDF", doc({json{{"type", "paragraph"}, {"content", {{{"type", "text"}, {"text", "Skript"}, {"marks", {{{"type", "link"}, {"attrs", {{"href", "/uploads/gross.pdf#page=2"}}}}}}}}}}}));

  CHECK(pair(a, b, "127.0.0.1:" + std::to_string(b.lan)));
  CHECK(wait_for([&] { return a.peer()["state"] == "ask"; }));
  CHECK(a.peer()["ask"]["here"] == 5 && a.peer()["ask"]["there"] == 4);
  CHECK(b.find("Nur A").is_null());  // nothing before the person said yes
  CHECK(sync(a, "begin") == "idle");
  CHECK(!fs::is_empty(a.dir / "vault" / ".synapse" / "before-sync") && !fs::is_empty(b.dir / "vault" / ".synapse" / "before-sync"));
  CHECK(b.text("Nur A") == "Text A\nFrage >> Antwort" && a.text("Nur B") == "Text B");
  CHECK(b.find("Nur A")["path"] == "Bio/Nur A.md" && a.find("Nur B")["path"] == "Chemie/Organik/Nur B.md");
  CHECK(fs::is_directory(b.dir / "vault" / "Leer" / "Unten"));
  CHECK(b.call("GET", "/api/tree")["folder_meta"]["Bio"]["color"] == "green");
  CHECK(b.call("GET", "/api/exams").size() == 1 && b.call("GET", "/api/exams")[0]["notes"].size() == 1);
  // the same file became one note, with the reviews of both
  int same = 0, different = 0;
  for (const auto& n : b.call("GET", "/api/notes")) same += n["title"] == "Gleich", different += n["title"] == "Verschieden";
  CHECK(same == 1 && different == 2);
  for (Device* d : {&a, &b}) CHECK(d->call("GET", "/api/notes/" + std::to_string(d->find("Gleich")["id"].get<int64_t>()) + "/cards")[0]["reps"] == 2);
  // each picture shows what it showed before
  for (Device* d : {&a, &b})
    for (const std::string who : {"a", "b"}) {
      const std::string src = d->content(d->find("Bild " + who)["id"])["content"][0]["attrs"]["src"];
      httplib::Client c("127.0.0.1", d->port);
      auto got = c.Get(src);
      CHECK(got && got->body == "PNG" + who + std::string(100, who[0]));
    }
  CHECK(fs::file_size(b.dir / "vault" / "attachments" / "gross.pdf") == 7'000'000);

  // --- nothing to do is really nothing ---
  a.stop(), b.stop();
  auto sum = [](const std::string& db) {
    Db raw(db);
    Stmt s(raw, "SELECT (SELECT COUNT(*) FROM note_versions) || ' ' || (SELECT COUNT(*) FROM notes) || ' ' || (SELECT seq FROM sqlite_sequence WHERE name = 'changes')");
    s.step();
    return s.col_text(0);
  };
  const auto compare = [&] {
    const json left = everything(a.db()), right = everything(b.db());
    CHECK(left == right);
    if (left != right) std::cerr << json::diff(left, right).dump().substr(0, 1500) << "\n";
  };
  compare();
  const std::string before = sum(a.db()) + sum(b.db());
  a.start(), b.start();
  a.call("PUT", "/api/peers/" + a.peer()["id"].get<std::string>(), {{"url", "127.0.0.1:" + std::to_string(b.lan)}, {"auto", false}});
  CHECK(sync(a) == "idle" && sync(a) == "idle");
  a.stop(), b.stop();
  CHECK(sum(a.db()) + sum(b.db()) == before);
  a.start(), b.start();
  a.call("PUT", "/api/peers/" + a.peer()["id"].get<std::string>(), {{"url", "127.0.0.1:" + std::to_string(b.lan)}});
  CHECK(sync(a) == "idle");

  // --- the cases of the design ---
  auto id = [](Device& d, const std::string& title) { return d.find(title)["id"].get<int64_t>(); };
  // changed on both, different places, same place
  a.write(id(a, "Nur B"), doc({p("Text B"), p("dazu von A")}));
  b.write(id(b, "Nur B"), doc({p("Neu am Anfang"), p("Text B")}));
  a.write(id(a, "Nur A"), doc({p("Text A von A"), p("Frage >> Antwort")}));
  b.write(id(b, "Nur A"), doc({p("Text A von B"), p("Frage >> Antwort")}));
  // deleted here, changed there, and the other way round
  a.call("DELETE", "/api/notes/" + std::to_string(id(a, "PDF")));
  const int64_t pdf = id(b, "PDF");
  b.write(pdf, doc({p("doch noch gebraucht")}));
  b.call("DELETE", "/api/notes/" + std::to_string(id(b, "Bild a")));
  // renamed here, moved there
  a.call("PUT", "/api/notes/" + std::to_string(id(a, "Bild b")), {{"title", "Bild B neu"}});
  b.call("PUT", "/api/notes/" + std::to_string(id(b, "Bild b")) + "/move", {{"folder", "Bilder"}});
  CHECK(sync(a) == "idle");
  for (Device* d : {&a, &b}) {
    CHECK(d->text("Nur B") == "Neu am Anfang\nText B\ndazu von A");
    CHECK(d->text("Nur A") == "Text A von A\nText A von B\nFrage >> Antwort");
    CHECK(d->text("PDF") == "doch noch gebraucht");
    CHECK(d->find("Bild a").is_null());
    CHECK(d->find("Bild B neu")["path"] == "Bilder/Bild B neu.md");
    CHECK(d->call("GET", "/api/peers/conflicts").size() == 1);
  }
  CHECK(a.call("GET", "/api/trash").size() == 1);

  // --- typing while sync changes the note ---
  {
    const int64_t n = id(a, "Nur B");
    const json open = a.call("GET", "/api/notes/" + std::to_string(n));
    b.write(id(b, "Nur B"), doc({p("Neu am Anfang"), p("Text B"), p("dazu von A"), p("spaeter von B")}));
    CHECK(sync(a) == "idle");
    // the editor still has the old text and saves what was typed into it
    json saved = a.call("PUT", "/api/notes/" + std::to_string(n), {{"content", doc({p("Neu am Anfang, getippt"), p("Text B"), p("dazu von A")}).dump()}, {"base", open["updated_at"]}});
    CHECK(saved["merged"] == true && plain_text(json::parse(saved["content"].get<std::string>())) == "Neu am Anfang, getippt\nText B\ndazu von A\nspaeter von B");
    // … and goes on typing before it has seen the answer
    saved = a.call("PUT", "/api/notes/" + std::to_string(n), {{"content", doc({p("Neu am Anfang, getippt und mehr"), p("Text B"), p("dazu von A")}).dump()}, {"base", saved["base"]}});
    CHECK(plain_text(json::parse(saved["content"].get<std::string>())) == "Neu am Anfang, getippt und mehr\nText B\ndazu von A\nspaeter von B");
    CHECK(sync(a) == "idle" && b.text("Nur B") == a.text("Nur B"));
  }

  // --- most notes deleted: ask first ---
  for (int i = 0; i < 12; ++i) a.note("Viele " + std::to_string(i), doc({p("v" + std::to_string(i))}), "Viele");
  CHECK(sync(a) == "idle" && !b.find("Viele 3").is_null());
  b.call("DELETE", "/api/folders?path=Viele");
  CHECK(sync(a) == "ask_delete" && a.peer()["ask"]["where"] == "here" && a.peer()["ask"]["count"] == 12);
  CHECK(!a.find("Viele 3").is_null());
  CHECK(sync(a, "deletions", {{"carry_out", false}}) == "idle" && !b.find("Viele 3").is_null() && !a.find("Viele 3").is_null());
  a.call("DELETE", "/api/folders?path=Viele");
  CHECK(sync(a) == "ask_delete" && a.peer()["ask"]["where"] == "there" && !b.find("Viele 3").is_null());
  CHECK(sync(a, "deletions", {{"carry_out", true}}) == "idle" && b.find("Viele 3").is_null());

  // --- there and back again on the side that is called: the way back has to arrive, too ---
  const int64_t back = b.note("Hin und her", doc({p("eins")}));
  CHECK(sync(a) == "idle");
  a.write(a.find("Hin und her")["id"], doc({p("eins"), p("zwei")}));
  CHECK(sync(a) == "idle" && b.text("Hin und her") == a.text("Hin und her"));
  const std::string both_texts = b.text("Hin und her");
  b.write(back, doc({p("drei")}));
  CHECK(sync(a) == "idle" && a.text("Hin und her") == "drei");
  b.write(back, doc({p("eins"), p("zwei")}));
  CHECK(sync(a) == "idle" && a.text("Hin und her") == both_texts);

  // --- "not similar": the later change wins, also after renaming ---
  {
    const auto hidden = [&](Device& d, const std::string& title) { return d.call("GET", "/api/notes/" + std::to_string(id(d, title)) + "/unlike"); };
    a.call("PUT", "/api/notes/" + std::to_string(id(a, "Nur A")) + "/unlike/" + std::to_string(id(a, "Nur B")));
    CHECK(hidden(a, "Nur B").size() == 1 && hidden(a, "Nur B")[0]["title"] == "Nur A");
    CHECK(sync(a) == "idle" && hidden(b, "Nur A").size() == 1 && hidden(b, "Nur A")[0]["title"] == "Nur B");
    b.call("PUT", "/api/notes/" + std::to_string(id(b, "Nur A")), {{"title", "Nur A neu"}});
    CHECK(sync(a) == "idle" && hidden(a, "Nur A neu").size() == 1);
    b.call("DELETE", "/api/notes/" + std::to_string(id(b, "Nur B")) + "/unlike/" + std::to_string(id(b, "Nur A neu")));
    CHECK(sync(a) == "idle" && hidden(a, "Nur B").empty() && hidden(b, "Nur B").empty());
    b.call("PUT", "/api/notes/" + std::to_string(id(b, "Nur A neu")), {{"title", "Nur A"}});
    CHECK(sync(a) == "idle");
    int status = 0;
    a.call("PUT", "/api/notes/" + std::to_string(id(a, "Nur A")) + "/unlike/" + std::to_string(id(a, "Nur A")), nullptr, &status);
    CHECK(status == 404);
    a.call("PUT", "/api/notes/" + std::to_string(id(a, "Nur A")) + "/unlike/999999", nullptr, &status);
    CHECK(status == 404);
  }

  // --- study settings: the later change wins ---
  b.call("PUT", "/api/settings", {{"study", {{"new_cards_per_day", 33}}}});
  CHECK(sync(a) == "idle" && a.call("GET", "/api/settings")["study"]["new_cards_per_day"] == 33);

  // --- a backup is put back on one side ---
  a.stop(), b.stop();
  compare();
  fs::copy_file(b.db(), root / "backup.db");
  b.start(), a.start();
  a.call("PUT", "/api/peers/" + a.peer()["id"].get<std::string>(), {{"url", "127.0.0.1:" + std::to_string(b.lan)}});
  a.write(id(a, "Nur B"), doc({p("nach der Sicherung")}));
  b.note("Neu auf B", doc({p("auch nach der Sicherung")}));
  CHECK(sync(a) == "idle");
  b.stop();
  fs::remove(b.db() + "-wal"), fs::remove(b.db() + "-shm");
  fs::copy_file(root / "backup.db", b.db(), fs::copy_options::overwrite_existing);
  fs::remove_all(b.dir / "vault" / "Neu auf B.md");
  b.start();
  a.call("PUT", "/api/peers/" + a.peer()["id"].get<std::string>(), {{"url", "127.0.0.1:" + std::to_string(b.lan)}});
  CHECK(sync(a) == "idle");
  for (Device* d : {&a, &b}) CHECK(d->text("Nur B") == "nach der Sicherung" && d->text("Neu auf B") == "auch nach der Sicherung");

  // --- removed: the other one is told and gets nothing ---
  b.call("DELETE", "/api/peers/" + b.peer()["id"].get<std::string>());
  CHECK(sync(a) == "error" && a.peer()["error"] == "removed");
}

// Pairs of notes that are not similar, as another device sends them.
void test_unlike(const fs::path& root) {
  fs::create_directories(root / "unlike");
  NoteStore store((root / "unlike" / "n.db").string());
  SyncStore sync_store(store, "x");
  SemanticIndex semantic(store, nullptr);
  Vault vault(store, root / "unlike" / "vault", [](int64_t) {}, [](int64_t) {});
  Service svc(store, semantic, vault);
  SyncApply apply(svc, sync_store);
  const auto n = [&](const char* title) { return svc.create_note(title, doc({p(title)}).dump(), "")["id"].get<int64_t>(); };
  const int64_t a = n("A"), b = n("B"), c = n("C");
  svc.set_unlike(a, b, true);
  const json row = apply.unlike()[0];
  CHECK(apply.unlike().size() == 1 && row[2] == true);
  auto later = [&](json r, bool active, int64_t by) { return r[2] = active, r[3] = r[3].get<int64_t>() + by, json::array({r}); };
  apply.take_unlike(later(row, false, -5));  // older
  CHECK(store.unlike_pairs().size() == 1);
  // The clock of the other device is a day ahead: a click here still counts.
  apply.take_unlike(later(row, false, 86'400'000));
  CHECK(store.unlike_pairs().empty());
  svc.set_unlike(b, a, true);
  CHECK(store.unlike_pairs().size() == 1 && svc.unlike(a)[0]["id"] == b && svc.unlike(b)[0]["id"] == a && svc.unlike(c).empty());
  const std::string x(32, 'a'), y(32, 'b');
  for (const json& bad : {json(nullptr), json(3), json::array({3}), json::array({{x, y, true}}), json::array({{y, x, true, 1}}), json::array({{x, x, true, 1}}), json::array({{x, "../b", true, 1}}),
                          json::array({{x, y, 1, 1}}), json::array({{x, y, true, "1"}})})
    CHECK(refuses([&] { apply.take_unlike(bad); }));
  apply.take_unlike(json::array({{x, y, true, 1}}));  // notes that are not here (yet)
  CHECK(store.unlike_pairs().size() == 1 && store.unlike().size() == 2);
  // two notes became one, and its new id has the later answer for the same pair
  sync_store.change_uid(store.uid(b), x);
  CHECK(store.unlike_pairs() == (std::vector<std::pair<int64_t, int64_t>>{store.uid(a) < x ? std::pair(a, b) : std::pair(b, a)}));
  // the graph leaves them out, even if they are still in the index
  store.set_semantic_links(c, {{a, 0.9f}});
  store.set_semantic_links(b, {{a, 0.9f}});
  CHECK(store.graph().edges.size() == 1);
  svc.delete_note(b);
  CHECK(store.unlike_pairs().empty() && svc.unlike(a).empty());
}

// Somebody between two devices, who can read and change everything they send.
void test_in_the_middle(const fs::path& root) {
  Device a(root, "ma"), b(root, "mb");
  b.call("POST", "/api/peers/listen", {{"on", true}});
  // he pretends to be b towards a and a towards b
  const auto k = noise::new_key_pair();
  httplib::Client to_b("127.0.0.1", b.lan);
  std::string pair_id;
  noise::Handshake left(noise::Handshake::XX, false, "synapse-sync-1 pairing", k), right(noise::Handshake::XX, true, "synapse-sync-1 pairing", k);
  noise::Cipher lin, lout, rin, rout;
  auto ask_b = [&](int step, const std::string& data) {
    auto r = to_b.Post("/api/sync/pair", json{{"pair", pair_id}, {"step", step}, {"data", secrets::base64_encode(data)}}.dump(), "application/json");
    const json j = json::parse(r->body);
    pair_id = j.value("pair", "");
    return secrets::base64_decode(j.value("data", ""));
  };
  httplib::Server middle;
  std::string nonce(32, 'm');
  middle.Post("/api/sync/pair", [&](const httplib::Request& req, httplib::Response& res) {
    const json j = json::parse(req.body);
    const std::string data = secrets::base64_decode(j["data"].get<std::string>());
    std::string out;
    if (j["step"] == 1) {
      left.read(data);
      right.read(ask_b(1, right.write()));
      out = left.write(R"({"name":"mb","proto":1})");
    } else if (j["step"] == 2) {
      left.read(data);
      lin = left.receiver(), lout = left.sender();
      const std::string last = right.write(R"({"name":"ma"})");
      rin = right.receiver(), rout = right.sender();
      rin.open(ask_b(2, last));
      out = lout.seal(noise::blake2b("Synapse pairing commitment" + left.hash() + nonce));
    } else if (j["step"] == 3) {
      // passing on the random number of a does not help: the number also depends on the two conversations
      rin.open(ask_b(3, rout.seal(lin.open(data))));
      out = lout.seal(nonce);
    }
    res.set_content(json{{"pair", std::string(32, '1')}, {"data", secrets::base64_encode(out)}}.dump(), "application/json");
  });
  const int port = middle.bind_to_any_port("127.0.0.1");
  std::thread t([&] { middle.listen_after_bind(); });
  middle.wait_until_ready();
  const json here = a.call("POST", "/api/peers/connect", {{"address", "127.0.0.1:" + std::to_string(port)}})["pairing"];
  const json there = b.call("GET", "/api/peers")["pairing"];
  CHECK(here["state"] == "compare" && there["state"] == "compare" && here["number"] != there["number"]);
  a.call("POST", "/api/peers/confirm", {{"same", false}});

  // he cannot change his mind after he has promised a random number
  middle.stop();
  t.join();
  httplib::Server cheat;
  noise::Handshake again(noise::Handshake::XX, false, "synapse-sync-1 pairing", k);
  noise::Cipher in, out;
  cheat.Post("/api/sync/pair", [&](const httplib::Request& req, httplib::Response& res) {
    const json j = json::parse(req.body);
    const std::string data = secrets::base64_decode(j["data"].get<std::string>());
    std::string answer;
    if (j["step"] == 1) again.read(data), answer = again.write(R"({"name":"mb","proto":1})");
    else if (j["step"] == 2) again.read(data), in = again.receiver(), out = again.sender(), answer = out.seal(std::string(64, 'c'));
    else answer = out.seal(nonce);
    res.set_content(json{{"pair", std::string(32, '1')}, {"data", secrets::base64_encode(answer)}}.dump(), "application/json");
  });
  const int port2 = cheat.bind_to_any_port("127.0.0.1");
  std::thread t2([&] { cheat.listen_after_bind(); });
  cheat.wait_until_ready();
  int status = 0;
  a.call("POST", "/api/peers/connect", {{"address", "127.0.0.1:" + std::to_string(port2)}}, &status);
  CHECK(status == 502);
  cheat.stop();
  t2.join();
}

// A connection that breaks at random: before the request arrives, or after it was carried out.
struct BadLine {
  httplib::Server srv;
  std::thread thread;
  int port = 0;
  std::atomic<int> target{0}, bad{0};  // percent
  std::mutex mu;
  std::mt19937 rng{7};
  std::string recorded, session;
  std::atomic<int> boxes{0};
  std::function<void()> on_box;  // before a message is handed on

  BadLine() {
    srv.set_payload_max_length(64 * 1024 * 1024);
    srv.Post(R"(/api/sync/\w+)", [this](const httplib::Request& req, httplib::Response& res) {
      int dice, order;
      {
        std::lock_guard lock(mu);
        dice = static_cast<int>(rng() % 100), order = static_cast<int>(rng() % 3);
        if (req.path == "/api/sync/box") recorded = req.body, session = req.get_header_value("X-Synapse-Session");
      }
      if (req.path == "/api/sync/box") {
        ++boxes;
        if (on_box) on_box();
      }
      const bool fail = dice < bad;
      if (fail && order == 0) return void(res.status = 502);
      httplib::Client c("127.0.0.1", target);
      c.set_read_timeout(60);
      httplib::Headers h;
      if (req.has_header("X-Synapse-Session")) h.emplace("X-Synapse-Session", req.get_header_value("X-Synapse-Session"));
      auto r = c.Post(req.path, h, req.body, "application/octet-stream");
      if (!r) return void(res.status = 502);
      res.status = r->status;
      std::string body = r->body;
      if (fail && order == 1) return void(res.status = 502);  // done there, but nobody hears of it
      if (fail && !body.empty()) body[body.size() / 2] = static_cast<char>(body[body.size() / 2] ^ 4);
      res.set_content(body, "application/octet-stream");
    });
    port = srv.bind_to_any_port("127.0.0.1");
    thread = std::thread([this] { srv.listen_after_bind(); });
    srv.wait_until_ready();
  }
  ~BadLine() {
    srv.stop();
    thread.join();
  }
};

std::set<std::string> words_in(const std::string& text) {
  std::set<std::string> out;
  for (size_t i = text.find("zz"); i != std::string::npos; i = text.find("zz", i + 1)) {
    size_t e = i + 2;
    while (e < text.size() && std::isdigit(static_cast<unsigned char>(text[e]))) ++e;
    out.insert(text.substr(i, e - i));
  }
  return out;
}

// Random work on both sides, exchanged over a connection that keeps breaking.
void test_random(const fs::path& root, unsigned seed, int steps) {
  std::mt19937 rng(seed);
  auto roll = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  Device a(root, "ra" + std::to_string(seed)), b(root, "rb" + std::to_string(seed));
  a.gone_is_fine = b.gone_is_fine = true;
  BadLine line;
  line.target = b.lan;
  int counter = 0;
  // words: all, who removed them on purpose, those that were on both sides at some time
  std::set<std::string> written, seen;
  std::map<std::string, std::set<std::string>> touched;
  auto word = [&] {
    const std::string w = "zz" + std::to_string(++counter);
    written.insert(w);
    return w;
  };
  auto touch = [&](Device& d, const json& gone) { for (const auto& w : words_in(gone.dump())) touched[w].insert(d.name); };
  auto block = [&]() -> json {
    switch (roll(6)) {
      case 0: return node("bulletList", {li({p(word())}), li({p(word()), node("bulletList", {li({p(word())})})})});
      case 1: return p("Frage " + word() + " >> Antwort " + word());
      case 2: return json{{"type", "callout"}, {"attrs", {{"kind", "tip"}}}, {"content", json::array({p(word()), p(word())})}};
      default: return p("Satz mit " + word() + " und " + word());
    }
  };
  auto random_note = [&](Device& d) -> json {
    const json all = d.call("GET", "/api/notes");
    return all.empty() ? json(nullptr) : all[static_cast<size_t>(roll(static_cast<int>(all.size())))];
  };
  const std::vector<std::string> folders = {"", "Uni", "Uni/Bio", "Privat", "Alt"};
  auto act = [&](Device& d) {
    const int what = roll(20);
    json n = random_note(d);
    if (n.is_null() || what < 4) return void(d.note("Notiz " + std::to_string(++counter), doc({block(), block(), block()}), folders[static_cast<size_t>(roll(5))]));
    const std::string url = "/api/notes/" + std::to_string(n["id"].get<int64_t>());
    if (what < 13) {
      json c = d.content(n["id"]);
      json& blocks = c["content"];
      const int kind = blocks.empty() ? 0 : roll(4);
      const size_t at = blocks.empty() ? 0 : static_cast<size_t>(roll(static_cast<int>(blocks.size())));
      if (kind <= 1) blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(at), block());
      else if (kind == 2) {
        // rewrite: the old words go on purpose
        touch(d, blocks[at]);
        blocks[at] = blocks[at]["type"] == "paragraph" ? p("Satz mit " + word() + " und " + word()) : block();
      } else if (blocks.size() > 1) {
        touch(d, blocks[at]);
        blocks.erase(at);
      }
      d.write(n["id"], c);
    } else if (what == 13) {
      touch(d, d.content(n["id"]));
      d.call("DELETE", url);
    } else if (what == 14) {
      d.call("PUT", url, {{"title", "Umbenannt " + std::to_string(++counter)}});
    } else if (what == 15) {
      d.call("PUT", url + "/move", {{"folder", folders[static_cast<size_t>(roll(5))]}});
    } else if (what == 16) {
      int ignore = 0;
      d.call("PUT", "/api/folders", {{"from", folders[static_cast<size_t>(1 + roll(4))]}, {"to", "Ordner " + std::to_string(++counter)}}, &ignore);
    } else if (what == 17) {
      const json exams = d.call("GET", "/api/exams");
      if (exams.empty()) d.call("POST", "/api/exams", {{"name", "Klausur"}, {"date", "2032-01-0" + std::to_string(1 + roll(9))}, {"note_ids", {n["id"]}}});
      else {
        json ids = json::array({n["id"]});
        for (const auto& x : exams[0]["notes"]) ids.push_back(x["id"]);
        d.call("PUT", "/api/exams/" + std::to_string(exams[0]["id"].get<int64_t>()), {{"name", "K" + std::to_string(roll(100))}, {"date", "2032-02-01"}, {"note_ids", ids}});
      }
    } else {
      const json cards = d.call("GET", url + "/cards");
      if (cards.is_array() && !cards.empty()) d.call("POST", "/api/cards/" + std::to_string(cards[0]["id"].get<int64_t>()) + "/review", {{"rating", 1 + roll(4)}});
    }
  };
  auto look = [&] {
    std::set<std::string> seen;
    for (Device* d : {&a, &b})
      for (const auto& n : d->call("GET", "/api/notes"))
        for (const auto& w : words_in(d->content(n["id"]).dump())) seen.insert(w);
    return seen;
  };

  for (int i = 0; i < 12; ++i) act(a), act(b);
  CHECK(pair(a, b, "127.0.0.1:" + std::to_string(line.port)));
  wait_for([&] { return a.peer()["state"] == "ask"; });
  line.bad = 12;
  sync(a, "begin");
  auto settle = [&] {  // whatever is asked gets an answer
    std::string s = a.peer()["state"];
    if (s == "ask") s = sync(a, "begin");
    if (s == "ask_delete") s = sync(a, "deletions", {{"carry_out", roll(2) == 0}});
    return s;
  };
  settle();
  for (int i = 0; i < steps; ++i) {
    // sometimes while a round is running
    const std::string id = a.peer()["id"];
    if (roll(3) == 0) a.call("POST", "/api/peers/" + id + "/sync", json::object());
    for (int k = roll(5); k >= 0; --k) act(roll(2) ? a : b);
    const auto now = look();
    if (sync(a) == "idle") seen.insert(now.begin(), now.end());
    settle();
    if (roll(12) == 0) {
      Device& d = roll(2) ? a : b;
      d.stop(), d.start();
      line.target = b.lan;
    }
  }
  line.bad = 0;
  std::string end;
  for (int i = 0; i < 6; ++i) sync(a), end = settle();
  CHECK(end == "idle");
  CHECK(a.peer()["problems"].empty());
  // recorded messages are worth nothing
  {
    httplib::Client c("127.0.0.1", b.lan);
    auto r = c.Post("/api/sync/box", httplib::Headers{{"X-Synapse-Session", line.session}}, line.recorded, "application/octet-stream");
    CHECK(r && r->status == 403);
  }
  a.stop(), b.stop();

  const json left = everything(a.db()), right = everything(b.db());
  if (left != right) {
    ++failures;
    std::cerr << "seed " << seed << ": the two devices differ\n";
    int shown = 0;
    for (const auto& d : json::diff(left, right))
      if (++shown < 6) std::cerr << "  " << d.dump().substr(0, 400) << "\n";
  }
  std::set<std::string> kept, current;
  for (Device* d : {&a, &b}) {
    NoteStore store(d->db());
    for (const auto& n : store.list()) {
      for (const auto& w : words_in(store.get(n.id)->content)) kept.insert(w), current.insert(w);
      for (const auto& v : store.versions(n.id))
        for (const auto& w : words_in(store.version(n.id, v.id)->second)) kept.insert(w);
    }
    for (const auto& t : store.trash())
      for (const auto& w : words_in(store.trashed(t.uid)->second)) kept.insert(w);
    // earlier texts of notes in the trash
    Db raw(d->db());
    Stmt s(raw, "SELECT v.id, v.note_uid FROM note_versions v JOIN deleted_notes t ON t.uid = v.note_uid");
    History h(raw);
    while (s.step()) {
      std::string content;
      if (h.get(s.col_text(1), s.col_int(0), content))
        for (const auto& w : words_in(content)) kept.insert(w);
    }
  }
  int lost = 0, vanished = 0;
  for (const auto& w : seen)
    // rewritten on both sides within minutes: like without sync, the history then only has the text from before
    if (!kept.count(w) && touched[w].size() < 2) ++lost, std::cerr << "  lost: " << w << "\n";
  for (const auto& w : written)
    if (!touched.count(w) && !current.count(w)) ++vanished, std::cerr << "  no longer in a note although nobody removed it: " << w << "\n";
  CHECK(lost == 0);
  CHECK(vanished == 0);
  if (lost || vanished || left != right) std::cerr << "seed " << seed << "\n";
}

// The clock of one device is an hour ahead: what happened there must neither get another time nor be counted again and again.
void test_clock_ahead(const fs::path& root) {
  Device a(root, "ka"), b(root, "kb");
  a.note("Zelle", doc({p("Die Zelle hat einen Kern.")}));
  CHECK(pair(a, b, "127.0.0.1:" + std::to_string(b.lan)));
  wait_for([&] { return a.peer()["state"] == "ask"; });
  CHECK(sync(a, "begin") == "idle");
  const int64_t ahead = now_ms() + 3'600'000;
  for (int i = 0; i < 2; ++i) {
    a.stop();
    {
      Db raw(a.db());
      Stmt(raw, "INSERT INTO explain_attempts(note_id, ts, score) SELECT id, ?, 0.5 FROM notes").bind(1, ahead + i).run();
    }
    a.start();
    for (int k = 0; k < 3; ++k) CHECK(sync(a) == "idle");
  }
  a.stop(), b.stop();
  for (Device* d : {&a, &b}) {
    Db raw(d->db());
    Stmt s(raw, "SELECT COUNT(*), MIN(ts) FROM explain_attempts");
    s.step();
    CHECK(s.col_int(0) == 2 && s.col_int(1) == ahead);
  }
}

// A partner that is removed in the middle of an exchange gets nothing more from then on.
void test_removed_meanwhile(const fs::path& root) {
  Device a(root, "wa"), b(root, "wb");
  BadLine line;
  line.target = b.lan;
  CHECK(pair(a, b, "127.0.0.1:" + std::to_string(line.port)));
  wait_for([&] { return a.peer()["state"] == "ask"; });
  CHECK(sync(a, "begin") == "idle");
  const std::string id = a.peer()["id"];
  a.call("PUT", "/api/peers/" + id, {{"auto", false}});
  wait_for([&] { return a.peer()["state"] != "syncing"; });
  a.note("Geheim", doc({p("nur noch hier")}));
  line.boxes = 0;
  line.on_box = [&] {
    if (line.boxes == 3) a.call("DELETE", "/api/peers/" + id);
  };
  a.call("POST", "/api/peers/" + id + "/sync", json::object());
  CHECK(wait_for([&] { return a.peer().is_null(); }));
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  CHECK(line.boxes == 3);
  CHECK(b.find("Geheim").is_null());
  a.stop();
  Db raw(a.db());
  Stmt s(raw, "SELECT (SELECT COUNT(*) FROM sync_peers) + (SELECT COUNT(*) FROM sync_base)");
  s.step();
  CHECK(s.col_int(0) == 0);
}

// A partner that was connected properly but sends nonsense, as if it had been taken over.
void test_bad_partner(const fs::path& root) {
  Device a(root, "honest");
  a.note("Notiz", doc({p("Text")}));
  const auto k = noise::new_key_pair();
  const std::string vault(32, 'a'), epoch(16, 'b'), nonce(32, 'n');
  noise::Handshake pairing(noise::Handshake::XX, false, "synapse-sync-1 pairing", k);
  noise::Cipher in, out;
  json hello = {{"proto", 1}, {"name", "X"}, {"vault", vault}, {"epoch", epoch}, {"seq", 5}, {"notes", 1}, {"canvases", 0}, {"linked", true}};
  json page = json::object();
  httplib::Server srv;
  srv.Post("/api/sync/pair", [&](const httplib::Request& req, httplib::Response& res) {
    const json j = json::parse(req.body);
    const std::string data = secrets::base64_decode(j["data"].get<std::string>());
    std::string answer;
    if (j["step"] == 1) pairing.read(data), answer = pairing.write(R"({"name":"X","proto":1})");
    else if (j["step"] == 2) pairing.read(data), in = pairing.receiver(), out = pairing.sender(), answer = out.seal(noise::blake2b("Synapse pairing commitment" + pairing.hash() + nonce));
    else if (j["step"] == 3) answer = out.seal(nonce);
    else answer = out.seal("yes");
    res.set_content(json{{"pair", std::string(32, '1')}, {"data", secrets::base64_encode(answer)}}.dump(), "application/json");
  });
  srv.Post("/api/sync/open", [&](const httplib::Request& req, httplib::Response& res) {
    noise::Handshake hs(noise::Handshake::IK, false, "synapse-sync-1 session", k);
    hs.read(req.body);
    res.set_content(hs.write(json{{"session", std::string(32, '2')}}.dump()), "application/octet-stream");
    in = hs.receiver(), out = hs.sender();
  });
  srv.Post("/api/sync/box", [&](const httplib::Request& req, httplib::Response& res) {
    const json q = json::parse(noise::open_long(in, req.body, 1 << 26));
    const json answer = q["op"] == "hello" ? hello : q["op"] == "pull" ? page : json{{"ok", true}};
    res.set_content(noise::seal_long(out, answer.dump()), "application/octet-stream");
  });
  const int port = srv.bind_to_any_port("127.0.0.1");
  std::thread t([&] { srv.listen_after_bind(); });
  srv.wait_until_ready();
  a.call("POST", "/api/peers/connect", {{"address", "127.0.0.1:" + std::to_string(port)}});
  a.call("POST", "/api/peers/confirm", {{"same", true}});
  CHECK(wait_for([&] { return !a.peer().is_null() && a.peer()["state"] == "ask"; }));

  // --- it is called, and its answers lack what belongs in there ---
  CHECK(sync(a, "begin") == "error");
  hello.erase("linked");
  CHECK(sync(a) == "error");
  hello["linked"] = true;
  const json note = {{"title", "../../Draussen"}, {"folder", "../../../oben"}, {"content", doc({p("x")}).dump()}, {"created", 1}, {"updated", 1}};
  page = {{"items", {{{"key", "note:" + std::string(32, 'c')}, {"at", 1}, {"stamp", 1}, {"value", note}}, {{"key", "note:" + std::string(32, 'd')}}}}, {"next", 5}};
  CHECK(sync(a) == "error");  // no `folders`, but the note is there and where it belongs
  CHECK(fs::exists(a.dir / "vault" / "oben" / "-..-Draussen.md"));
  page = {{"items", {{{"key", "canvas:../../x.canvas"}, {"value", {{"text", "{}"}}}}}}, {"next", 5}};
  hello["seq"] = 6;
  CHECK(sync(a) == "error");
  CHECK(!fs::exists(a.dir / "x.canvas") && !fs::exists(root / "x.canvas"));

  // --- it calls ---
  noise::Handshake hs(noise::Handshake::IK, true, "synapse-sync-1 session", k, pairing.remote());
  httplib::Client c("127.0.0.1", a.lan);
  auto r = c.Post("/api/sync/open", hs.write(), "application/octet-stream");
  CHECK(r && r->status == 200);
  const std::string session = json::parse(hs.read(r->body))["session"];
  noise::Cipher to = hs.sender(), from = hs.receiver();
  const auto ask = [&](const json& q) -> json {
    auto got = c.Post("/api/sync/box", httplib::Headers{{"X-Synapse-Session", session}}, noise::seal_long(to, q.dump()), "application/octet-stream");
    if (!got || got->status != 200) return "no answer";
    return json::parse(noise::open_long(from, got->body, 1 << 26));
  };
  CHECK(ask({{"op", "begin"}, {"vault", vault}, {"epoch", epoch}})["ok"] == true);
  const json results = ask({{"op", "push"}, {"items", {{{"key", "note:" + std::string(32, 'e')}, {"expect", ""}}, {{"key", "exam:" + std::string(32, 'e')}, {"expect", ""}}, 7, {{"key", "note:" + std::string(32, 'f')}, {"expect", ""}, {"value", note}}}}})["results"];
  CHECK(results.size() == 4 && results[2].contains("error") && results[3].contains("hash"));
  // parts of a file that do not fit together, or are not what they were said to be
  const auto part = [&](const char* name, int64_t size, int64_t offset, const std::string& data) {
    return ask({{"op", "put_file"}, {"name", name}, {"sha", std::string(64, '0')}, {"size", size}, {"offset", offset}, {"data", secrets::base64_encode(data)}});
  };
  for (const json& x : {part("../x.png", 1, 0, "x"), part("x.png", 1, 0, "xx"), part("x.png", -1, 0, ""), part("x.png", 5, 3, "xx"), part("x.png", 1, 0, "x"), part("x.png", int64_t{1} << 40, 0, "x")})
    CHECK(x.contains("error"));
  CHECK(!fs::exists(a.dir / "vault" / "x.png") && !fs::exists(a.dir / "vault" / "attachments" / "x.png"));
  CHECK(a.text("Notiz") == "Text");
  srv.stop();
  t.join();
}

// The same note open in two windows (or on the phone and the computer): both write.
void test_two_windows(const fs::path& root) {
  Device a(root, "windows");
  const int64_t id = a.note("Notiz", doc({p("eins"), p("zwei"), p("drei"), p("vier"), p("fuenf")}));
  const std::string url = "/api/notes/" + std::to_string(id);
  const auto save = [&](const char* editor, json base, const std::vector<std::string>& lines) {
    json d = json::array();
    for (const auto& l : lines) d.push_back(p(l));
    return a.call("PUT", url, {{"title", "Notiz"}, {"content", node("doc", d).dump()}, {"base", base}, {"editor", editor}});
  };
  const auto text = [&] { std::string t = a.text("Notiz"); std::replace(t.begin(), t.end(), '\n', '|'); return t; };
  const json open = a.call("GET", url)["updated_at"];
  json one = save("one", open, {"eins A", "zwei", "drei", "vier", "fuenf"});
  CHECK(!one.contains("merged") && !one.contains("replaced"));
  // the other window still has the old text
  json two = save("two", open, {"eins", "zwei", "drei", "vier", "fuenf B"});
  CHECK(two["merged"] == true && text() == "eins A|zwei|drei|vier|fuenf B");
  // … goes on before it saw the answer, and the first one goes on from what it had
  two = save("two", two["base"], {"eins", "zwei", "drei", "vier B", "fuenf B"});
  CHECK(text() == "eins A|zwei|drei|vier B|fuenf B");
  one = save("one", one["updated_at"], {"eins A", "zwei A", "drei", "vier", "fuenf"});
  CHECK(one["merged"] == true && text() == "eins A|zwei A|drei|vier B|fuenf B");

  // saved, but the answer got lost: the same window sends more, from the same beginning. That is no conflict with itself …
  json base = a.call("GET", url)["updated_at"];
  save("one", base, {"eins A", "zwei A", "drei hal", "vier B", "fuenf B"});
  one = save("one", base, {"eins A", "zwei A", "drei hallo", "vier B", "fuenf B"});
  CHECK(!one.contains("merged") && text() == "eins A|zwei A|drei hallo|vier B|fuenf B");
  // … not even if the other one wrote in between
  base = one["updated_at"];
  one = save("one", base, {"eins A", "zwei A", "drei hallo du", "vier B", "fuenf B"});
  save("two", one["updated_at"], {"eins A", "zwei A", "drei hallo du", "vier B", "fuenf C"});
  save("one", base, {"eins A", "zwei A", "drei hallo du da", "vier B", "fuenf B"});
  CHECK(text() == "eins A|zwei A|drei hallo du da|vier B|fuenf C");
  save("one", base, {"eins A", "zwei A", "drei hallo du da!", "vier B", "fuenf B"});  // that answer was lost, too
  CHECK(text() == "eins A|zwei A|drei hallo du da!|vier B|fuenf C");

  // both in the same paragraph: both are there
  base = a.call("GET", url)["updated_at"];
  save("one", base, {"eins von A", "zwei A", "drei hallo du da!", "vier B", "fuenf C"});
  two = save("two", base, {"eins von B", "zwei A", "drei hallo du da!", "vier B", "fuenf C"});
  CHECK(two["merged"] == true && text().find("eins von A") != std::string::npos && text().find("eins von B") != std::string::npos);

  // a program (or an older window) writes without saying where it began
  a.write(id, doc({p("eins"), p("zwei"), p("drei"), p("vier"), p("fuenf")}));
  base = a.call("GET", url)["updated_at"];
  a.write(id, doc({p("eins"), p("zwei"), p("drei"), p("vier"), p("fuenf"), p("vom Programm")}));
  CHECK(save("one", base, {"eins getippt", "zwei", "drei", "vier", "fuenf"})["merged"] == true && text() == "eins getippt|zwei|drei|vier|fuenf|vom Programm");

  // the whole note written anew on both sides: one box with both
  base = a.call("GET", url)["updated_at"];
  save("one", base, {"a1", "a2", "a3"});
  two = save("two", base, {"b1", "b2", "b3"});
  CHECK(two["merged"] == true && text().find("a1") != std::string::npos && text().find("b3") != std::string::npos);

  // every line changed on both sides cannot be brought together: the window is told, and the other text is in the history
  const auto lines = [](const std::string& end) {
    std::vector<std::string> out;
    for (const char* n : {"erste", "zweite", "dritte", "vierte", "fuenfte", "sechste"}) out.push_back("Das ist die " + std::string(n) + " Zeile der Notiz" + end);
    return out;
  };
  save("one", a.call("GET", url)["updated_at"], lines(""));
  base = a.call("GET", url)["updated_at"];
  save("one", base, lines(" von A"));
  two = save("two", base, lines(" von B"));
  CHECK(two["replaced"] == true && text().find("von A") == std::string::npos && text().find("sechste Zeile der Notiz von B") != std::string::npos);
  const json versions = a.call("GET", url + "/versions");
  bool kept = false;
  for (const auto& v : versions)
    kept = kept || a.call("GET", url + "/versions/" + std::to_string(v["id"].get<int64_t>())).dump().find("sechste Zeile der Notiz von A") != std::string::npos;
  CHECK(kept);

  // deleted in one window, still open in the other: what is typed there goes to the trash with the note and comes back with it
  base = a.call("GET", url)["updated_at"];
  a.call("DELETE", url);
  int status = 0;
  const auto late = [&](const char* title, const char* words) { return a.call("PUT", url, {{"title", title}, {"content", doc({p(words)}).dump()}, {"base", base}, {"editor", "two"}}, &status); };
  const json gone = late("Notiz", "noch getippt");
  CHECK(status == 410 && gone["key"].is_string());
  late("Neuer Titel", "noch getippt und mehr");
  CHECK(status == 410 && a.find("Notiz").is_null() && a.call("GET", "/api/trash").size() == 1);
  const json back = a.call("POST", "/api/trash/restore", {{"keys", {gone["key"]}}});
  CHECK(back["restored"].size() == 1 && a.text("Neuer Titel") == "noch getippt und mehr");
  late("Neuer Titel", "zu spaet");  // the note is back under another number
  CHECK(status == 404 && a.text("Neuer Titel") == "noch getippt und mehr");
}

// ---- canvases ---

std::map<std::string, std::string> boards(const Device& d, const std::string& below = "") {
  std::map<std::string, std::string> out;
  const fs::path vault = d.dir / "vault" / below;
  if (!fs::exists(vault)) return out;
  for (const auto& e : fs::recursive_directory_iterator(vault)) {
    const std::string path = e.path().lexically_relative(vault).generic_string();
    if (e.path().extension() != ".canvas" || (below.empty() && path.rfind(".trash", 0) == 0)) continue;
    std::ifstream in(e.path(), std::ios::binary);
    out[path] = std::string(std::istreambuf_iterator<char>(in), {});
  }
  return out;
}

json put_board(Device& d, const std::string& path, const std::string& text) {
  const json now = d.call("GET", "/api/canvas?path=" + httplib::encode_uri_component(path));
  return d.call("PUT", "/api/canvas", {{"path", path}, {"text", text}, {"base", now["hash"]}});
}

void test_canvases(const fs::path& root) {
  Device a(root, "ca"), b(root, "cb");
  auto file = [](Device& d, const std::string& name, const std::string& data) {
    fs::create_directories((d.dir / "vault" / name).parent_path());
    std::ofstream(d.dir / "vault" / name, std::ios::binary) << data;
  };
  const std::string plan = a.call("POST", "/api/canvas", {{"folder", "Uni"}, {"title", "Plan"}, {"text", board({card("a", "eins"), card("b", "zwei")})}})["path"];
  file(a, "attachments/bild.png", "Bild von A");
  file(b, "attachments/bild.png", "Bild von B");
  a.call("POST", "/api/canvas", {{"folder", ""}, {"title", "Bilder"}, {"text", board({{{"id", "p"}, {"type", "file"}, {"file", "attachments/bild.png"}, {"x", 0}, {"y", 0}, {"width", 9}, {"height", 9}}})}});
  file(a, "Gleich.canvas", board({card("g", "gleich")}));
  file(b, "Gleich.canvas", json::parse(board({card("g", "gleich")})).dump(2));
  file(a, "Anders.canvas", board({card("g", "von A")}));
  file(b, "Anders.canvas", board({card("g", "von B")}));
  file(a, "Kaputt.canvas", "{das ist kein JSON");
  file(b, "Leer.canvas", "");
  CHECK(pair(a, b, "127.0.0.1:" + std::to_string(b.lan)));
  wait_for([&] { return a.peer()["state"] == "ask"; });
  CHECK(sync(a, "begin") == "idle" && sync(a) == "idle");
  auto left = boards(a), right = boards(b);
  CHECK(left.count("Kaputt.canvas") && !right.count("Kaputt.canvas"));  // not a canvas: stays where it is, and is said to
  CHECK(a.peer()["problems"].size() == 1 && a.peer()["problems"][0]["title"] == "Kaputt.canvas");
  left.erase("Kaputt.canvas");
  CHECK(left == right && left.count(plan) && left.count("Leer.canvas") && left.count("Gleich.canvas"));
  CHECK(left.size() == 6);  // Plan, Bilder, Gleich, Leer, Anders and the other Anders beside it
  std::string all;
  for (const auto& [_, t] : left) all += t;
  CHECK(all.find("von A") != std::string::npos && all.find("von B") != std::string::npos);
  // two different pictures of the same name: the card of A shows the one of A on both devices
  for (Device* d : {&a, &b}) {
    const std::string shown = json::parse(boards(*d)["Bilder.canvas"])["nodes"][0]["file"];
    std::ifstream in(d->dir / "vault" / fs::path(shown), std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "Bild von A");
  }

  // changed on both, also in the same card
  put_board(a, plan, board({card("a", "eins A"), card("b", "zwei")}));
  put_board(b, plan, board({card("a", "eins"), card("b", "zwei"), card("c", "drei B")}));
  CHECK(sync(a) == "idle" && json::parse(boards(b)[plan])["nodes"].size() == 3 && boards(a)[plan] == boards(b)[plan]);
  put_board(a, plan, board({card("a", "Anfang A")}));
  put_board(b, plan, board({card("a", "Anfang B"), card("b", "zwei"), card("c", "drei B")}));
  CHECK(sync(a) == "idle" && sync(a) == "idle");
  left = boards(a), left.erase("Kaputt.canvas"), all.clear();
  for (const auto& [_, t] : left) all += t;
  CHECK(left == boards(b) && all.find("Anfang A") != std::string::npos && all.find("Anfang B") != std::string::npos);

  json second = a.call("GET", "/api/peers/conflicts");  // of Anders and of Plan
  CHECK(second.size() == 2 && second[0]["canvas"].is_string() && a.peer()["error"] == "" && a.call("GET", "/api/peers")["conflicts"] == 2);
  a.call("POST", "/api/peers/conflicts/canvas/resolved", {{"path", second[0]["canvas"]}});
  a.call("DELETE", "/api/canvas?path=" + httplib::encode_uri_component(second[1]["canvas"].get<std::string>()));
  CHECK(a.call("GET", "/api/peers/conflicts").empty());

  // renamed, deleted; a file that cannot be read there is left alone
  a.call("PUT", "/api/canvas/move", {{"path", "Leer.canvas"}, {"folder", "Neu"}, {"title", "Woanders"}});
  a.call("DELETE", "/api/canvas?path=Gleich.canvas");
  CHECK(sync(a) == "idle" && boards(b).count("Neu/Woanders.canvas") && !boards(b).count("Leer.canvas") && !boards(b).count("Gleich.canvas"));
  CHECK(boards(b, ".trash").count("Gleich.canvas"));
  file(b, "Neu/Woanders.canvas", "{halb geschrieben");
  put_board(a, "Neu/Woanders.canvas", board({card("n", "neu")}));
  CHECK(sync(a) == "idle" && boards(b)["Neu/Woanders.canvas"] == "{halb geschrieben" && json::parse(boards(a)["Neu/Woanders.canvas"])["nodes"].size() == 1);
  file(b, "Neu/Woanders.canvas", boards(a)["Neu/Woanders.canvas"]);
  CHECK(sync(a) == "idle" && sync(a) == "idle");

  // arrives there and is deleted at once, before that side has looked at its files again
  a.call("POST", "/api/canvas", {{"folder", ""}, {"title", "Kurz"}, {"text", board({card("k", "kurz da")})}});
  CHECK(sync(a) == "idle" && boards(b).count("Kurz.canvas"));
  b.call("DELETE", "/api/canvas?path=Kurz.canvas");
  CHECK(sync(a) == "idle" && !boards(a).count("Kurz.canvas"));

  // a whole folder of them gone: asks first
  for (int i = 0; i < 12; ++i) file(a, "Viele/" + std::to_string(i) + ".canvas", board({card("x", "Nr. " + std::to_string(i))}));
  CHECK(sync(a) == "idle" && boards(b).count("Viele/11.canvas"));
  fs::remove_all(a.dir / "vault" / "Viele");
  CHECK(sync(a) == "ask_delete" && a.peer()["ask"]["where"] == "there" && a.peer()["ask"]["count"] == 12);
  CHECK(sync(a, "deletions", {{"carry_out", false}}) == "idle" && boards(a).count("Viele/11.canvas"));
}

// Cards are added, moved, rewritten and deleted on both devices over a bad line: nothing may get lost, and in the
// end both have the same files.
void test_random_canvases(const fs::path& root, unsigned seed, int steps) {
  std::mt19937 rng(seed);
  auto roll = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  Device a(root, "xa" + std::to_string(seed)), b(root, "xb" + std::to_string(seed));
  BadLine line;
  line.target = b.lan;
  int counter = 0;
  std::set<std::string> written, removed;
  auto word = [&] {
    const std::string w = "zz" + std::to_string(++counter);
    written.insert(w);
    return w;
  };
  auto act = [&](Device& d) {
    auto all = boards(d);
    const int what = roll(12);
    if (all.empty() || what == 0) return void(d.call("POST", "/api/canvas", {{"folder", roll(2) ? "Uni" : ""}, {"title", "Tafel " + std::to_string(roll(6))}, {"text", board({card("n" + std::to_string(++counter), word())})}}));
    auto it = all.begin();
    std::advance(it, roll(static_cast<int>(all.size())));
    if (what == 1) return void(d.call("PUT", "/api/canvas/move", {{"path", it->first}, {"folder", roll(2) ? "Uni" : "Alt"}, {"title", "Tafel " + std::to_string(roll(6))}}));
    if (what == 2) {
      for (const auto& w : words_in(it->second)) removed.insert(w);
      return void(d.call("DELETE", "/api/canvas?path=" + httplib::encode_uri_component(it->first)));
    }
    json c = json::parse(it->second);
    json& nodes = c["nodes"];
    const size_t at = nodes.empty() ? 0 : static_cast<size_t>(roll(static_cast<int>(nodes.size())));
    if (what < 6 || nodes.empty()) nodes.push_back(card("n" + std::to_string(++counter), word(), counter));
    else if (what < 8) nodes[at]["x"] = counter;
    else if (what < 10) {
      for (const auto& w : words_in(nodes[at].dump())) removed.insert(w);
      nodes[at]["text"] = word();
    } else if (what == 10) nodes[at]["text"] = nodes[at]["text"].get<std::string>() + " " + word();
    else {
      for (const auto& w : words_in(nodes[at].dump())) removed.insert(w);
      nodes.erase(at);
    }
    put_board(d, it->first, c.dump());
  };
  for (int i = 0; i < 6; ++i) act(a), act(b);
  CHECK(pair(a, b, "127.0.0.1:" + std::to_string(line.port)));
  wait_for([&] { return a.peer()["state"] == "ask"; });
  line.bad = 12;
  sync(a, "begin");
  auto settle = [&] {
    std::string s = a.peer()["state"];
    if (s == "ask") s = sync(a, "begin");
    if (s == "ask_delete") s = sync(a, "deletions", {{"carry_out", roll(2) == 0}});
    return s;
  };
  settle();
  for (int i = 0; i < steps; ++i) {
    for (int k = roll(5); k >= 0; --k) act(roll(2) ? a : b);
    sync(a), settle();
  }
  line.bad = 0;
  std::string end;
  for (int i = 0; i < 6; ++i) sync(a), end = settle();
  const auto left = boards(a), right = boards(b);
  std::string all;
  for (const auto& [path, text] : left) all += text;
  const auto there = words_in(all);
  int lost = 0;
  for (const auto& w : written)
    if (!removed.count(w) && !there.count(w)) ++lost, std::cerr << "  lost: " << w << "\n";
  CHECK(end == "idle" && left == right && lost == 0 && a.peer()["problems"].empty());
  if (end == "idle" && left == right && !lost) return;
  std::cerr << "canvases, seed " << seed << ": " << end << " " << a.peer()["problems"].dump() << "\n";
  for (const auto* x : {&left, &right})
    for (const auto& [path, text] : *x)
      if (const auto& y = x == &left ? right : left; !y.count(path) || y.at(path) != text) std::cerr << "  only " << (x == &left ? a : b).name << ": " << path << " " << text.substr(0, 400) << "\n";
}

// A database from an older version, and a vault folder that was copied to another computer.
void test_old_and_copied(const fs::path& root, const char* old_schema) {
  fs::create_directories(root / "old" / "vault" / ".synapse");
  {
    Db db((root / "old" / "vault" / ".synapse" / "synapse.db").string());
    db.exec(old_schema);
    // two reviews with the same time were possible then
    db.exec("INSERT INTO review_log(card_id, ts, rating, state_before) VALUES (7, 1500, 3, 0), (7, 2500, 4, 2);"
            "INSERT INTO explain_attempts(note_id, ts, score) VALUES (3, 1700, 0.5), (3, 1700, 0.5)");
  }
  Device a(root, "old"), b(root, "new");
  b.note("Neu", doc({p("neuer Text")}));
  const std::string zelle = a.text("Zelle");
  CHECK(pair(b, a, "127.0.0.1:" + std::to_string(a.lan)));
  CHECK(wait_for([&] { return b.peer()["state"] == "ask"; }));
  CHECK(sync(b, "begin") == "idle");
  CHECK(b.text("Zelle") == zelle && !b.find("Mitose").is_null() && a.text("Neu") == "neuer Text");
  CHECK(b.call("GET", "/api/exams").size() == 1);
  // the copy
  a.stop();
  fs::create_directories(root / "copy");
  fs::copy(root / "old" / "vault", root / "copy" / "vault", fs::copy_options::recursive);
  a.start();
  Device c(root, "copy");
  CHECK(c.peer().is_null());
  a.write(a.find("Zelle")["id"], doc({p("im Original geaendert")}));
  c.write(c.find("Mitose")["id"], doc({p("in der Kopie geaendert")}));
  CHECK(pair(c, a, "127.0.0.1:" + std::to_string(a.lan)));
  CHECK(wait_for([&] { return c.peer()["state"] == "ask"; }));
  CHECK(sync(c, "begin") == "idle");
  for (Device* d : {&a, &c}) {
    CHECK(d->call("GET", "/api/notes").size() == 3);  // nothing twice
    CHECK(d->text("Zelle") == "im Original geaendert" && d->text("Mitose") == "in der Kopie geaendert");
  }
  a.stop(), c.stop();
  CHECK(everything(a.db()) == everything(c.db()));
}

// Three devices, each connected to both others: every change goes round, and nobody may see it as a new one.
void test_three(const fs::path& root, unsigned seed) {
  std::mt19937 rng(seed);
  Device a(root, "ta" + std::to_string(seed)), b(root, "tb" + std::to_string(seed)), c(root, "tc" + std::to_string(seed));
  const std::vector<std::pair<Device*, Device*>> links = {{&a, &b}, {&c, &b}, {&a, &c}};
  auto partner = [](Device& d, const Device& of) -> json {
    const json status = d.call("GET", "/api/peers");
    for (const auto& p : status["peers"])
      if (p["url"] == "http://127.0.0.1:" + std::to_string(of.lan)) return p;
    return nullptr;
  };
  auto run = [&](Device& d, Device& of, const std::string& what) {
    const std::string url = "/api/peers/" + partner(d, of)["id"].get<std::string>();
    wait_for([&] { return partner(d, of)["state"] != "syncing"; });
    d.call("POST", url + "/" + what, json::object());
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    std::string state;
    wait_for([&] { return (state = partner(d, of)["state"]) != "syncing"; });
    return state;
  };
  a.note("Gemeinsam", doc({p("eins"), p("zwei"), p("drei"), p("vier"), p("Frage >> Antwort")}));
  for (auto [from, to] : links) {
    to->call("POST", "/api/peers/listen", {{"on", true}});
    from->call("POST", "/api/peers/connect", {{"address", "127.0.0.1:" + std::to_string(to->lan)}});
    from->call("POST", "/api/peers/confirm", {{"same", true}});
    to->call("POST", "/api/peers/confirm", {{"same", true}});
    CHECK(wait_for([&, f = from, t = to] { return !partner(*f, *t).is_null() && partner(*f, *t)["state"] == "ask"; }));
    CHECK(run(*from, *to, "begin") == "idle");
  }
  int counter = 0;
  std::set<std::string> written;
  for (int i = 0; i < 25; ++i) {
    for (Device* d : {&a, &b, &c}) {
      if (rng() % 3 == 0) continue;
      const json all = d->call("GET", "/api/notes");
      const std::string w = "zz" + std::to_string(++counter);
      written.insert(w);
      if (rng() % 6 == 0) {
        d->note("Notiz " + w, doc({p(w)}));
        continue;
      }
      const int64_t id = all[rng() % all.size()]["id"];
      json text = d->content(id);
      json& blocks = text["content"];
      blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(rng() % (blocks.size() + 1)), p(w));
      d->write(id, text);
    }
    auto [from, to] = links[rng() % 3];
    CHECK(run(*from, *to, "sync") == "idle");
  }
  for (int i = 0; i < 3; ++i)
    for (auto [from, to] : links) CHECK(run(*from, *to, "sync") == "idle");
  a.stop(), b.stop(), c.stop();
  const json end = everything(a.db());
  for (const Device* d : {&b, &c}) {
    const json other = everything(d->db());
    CHECK(end == other);
    int shown = 0;
    if (end != other)
      for (const auto& x : json::diff(end, other))
        if (++shown < 6) std::cerr << "  " << d->name << " " << x.dump().substr(0, 400) << "\n";
  }
  const std::string text = end.dump();
  const auto have = words_in(text);
  for (const auto& w : written) CHECK(have.count(w));
  // … and never twice in one note. (A note whose texts have no common past may be there twice, which is safe.)
  for (const auto& [key, v] : end.items()) {
    if (key.rfind("note:", 0) != 0) continue;
    const std::string t = plain_text(parse_content(v["content"])) + "\n";
    for (const auto& w : words_in(t)) {
      const bool once = t.find(w + "\n") == t.rfind(w + "\n");
      CHECK(once);
      if (!once) std::cerr << "  " << w << " twice in " << key << ": " << json(t).dump() << "\n";
    }
  }
  if (failures) std::cerr << "three devices, seed " << seed << "\n";
}

void test_many_notes(const fs::path& root, int count) {
  {
    fs::create_directories(root / "big" / "vault" / ".synapse");
    NoteStore store((root / "big" / "vault" / ".synapse" / "synapse.db").string());
    std::string filler;
    for (int i = 0; i < 40; ++i) filler += "Ein ganzer Satz mit einigen Woertern darin. ";
    for (int i = 0; i < count; ++i) store.create("Notiz " + std::to_string(i), doc({p(filler + std::to_string(i)), p("Frage " + std::to_string(i) + " >> Antwort"), p(filler)}).dump());
  }
  Device a(root, "big"), b(root, "empty");
  CHECK(pair(a, b, "127.0.0.1:" + std::to_string(b.lan)));
  wait_for([&] { return a.peer()["state"] == "ask"; });
  auto t0 = std::chrono::steady_clock::now();
  auto ms = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); };
  a.call("POST", "/api/peers/" + a.peer()["id"].get<std::string>() + "/begin", json::object());
  CHECK(wait_for([&] { return a.peer()["state"] == "idle"; }, 300'000));
  std::cout << "sync: " << count << " notes the first time in " << ms() << " ms";
  CHECK(static_cast<int>(b.call("GET", "/api/notes").size()) == count);
  a.write(a.find("Notiz 7")["id"], doc({p("eine Aenderung")}));
  t0 = std::chrono::steady_clock::now();
  CHECK(sync(a) == "idle");
  std::cout << ", one change in " << ms() << " ms" << std::endl;
  CHECK(b.text("Notiz 7") == "eine Aenderung");
}

}  // namespace

int test_sync(bool thorough, const char* old_schema) {
  const fs::path root = fs::temp_directory_path() / ("synapse-sync-" + std::to_string(std::random_device{}()));
  fs::create_directories(root);
  test_noise_vectors();
  test_noise_attacks();
  test_merge();
  test_sync_input();
  test_uid_follows();
  test_merge_canvas();
  test_unlike(root);
  test_two_devices(root);
  test_in_the_middle(root);
  test_old_and_copied(root, old_schema);
  test_clock_ahead(root);
  test_removed_meanwhile(root);
  test_bad_partner(root);
  test_two_windows(root);
  test_random(root, 1, 8);
  test_canvases(root);
  test_random_canvases(root, 1, 8);
  if (thorough && !std::getenv("SYNC_ONLY")) test_three(root, 409), test_three(root, 617), test_random_canvases(root, 415, 25);  // went wrong once
  test_three(root, 1);
  if (thorough) {
    const char* from = std::getenv("SYNC_SEED");
    const char* n = std::getenv("SYNC_RUNS");
    const unsigned first = from ? static_cast<unsigned>(std::atoi(from)) : 100;
    if (const char* only = std::getenv("SYNC_ONLY")) {  // one run again, to look for the reason
      if (only == std::string("three")) test_three(root, first);
      else if (only == std::string("canvases")) test_random_canvases(root, first, 25);
      else test_random(root, first, 25);
      std::cerr << "left in " << root << "\n";
      return failures;
    }
    for (unsigned s = first; s < first + (n ? static_cast<unsigned>(std::atoi(n)) : 5); ++s) test_random(root, s, 25), test_random_canvases(root, s, 25), test_three(root, s);
    test_many_notes(root, std::getenv("SYNC_NOTES") ? std::atoi(std::getenv("SYNC_NOTES")) : 2000);
  }
  std::error_code ec;
  fs::remove_all(root, ec);
  return failures;
}
