#include "sync_apply.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#include "content.hpp"
#include "markdown.hpp"
#include "secrets.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include "sync_canvas.hpp"
#include "sync_merge.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

constexpr size_t kFilePart = 3 * 1024 * 1024;

// Logical time of a state; nonsense counts as "long ago".
int64_t stamp_of(const json& item) {
  constexpr int64_t kLast = 253'402'300'799'000;  // year 9999 in ms
  const json s = item.value("stamp", json());
  if (!s.is_number_integer() || (s.is_number_unsigned() && s.get<uint64_t>() > static_cast<uint64_t>(kLast))) return 0;
  return std::max<int64_t>(0, s.get<int64_t>());
}

[[noreturn]] void bad(const std::string& why) { throw std::invalid_argument(why); }

std::string text(const json& j, const char* key, size_t max) {
  if (!j.contains(key) || !j[key].is_string()) bad(std::string(key) + " is missing");
  std::string s = j[key];
  if (s.size() > max) bad(std::string(key) + " is too long");
  if (s.find('\0') != std::string::npos) bad(std::string(key) + " contains a NUL character");
  return s;
}

int64_t number(const json& j, const char* key) {
  if (!j.contains(key) || !j[key].is_number_integer()) bad(std::string(key) + " is missing");
  if (j[key].is_number_unsigned() && j[key].get<uint64_t>() > static_cast<uint64_t>(INT64_MAX)) bad(std::string(key) + " is too large");
  return j[key].get<int64_t>();
}

double real(const json& j, double min, double max) {
  if (!j.is_number()) bad("number expected");
  const double d = j.get<double>();
  if (!std::isfinite(d) || d < min || d > max) bad("number out of range");
  return d;
}

// A clock that is ahead must not win for ever.
int64_t past(int64_t ms) { return std::clamp<int64_t>(ms, 0, now_ms()); }

constexpr int64_t kCentury = 100ll * 366 * 86'400'000;

json clean_note(const json& v) {
  json out = {{"title", text(v, "title", 1000)}, {"folder", Vault::clean_folder(text(v, "folder", 2000))},
              {"content", text(v, "content", SyncApply::kMaxNote)}, {"created", past(number(v, "created"))}, {"updated", past(number(v, "updated"))}};
  const std::string content = out["content"];
  const json doc = json::parse(content, nullptr, false);
  // only documents: plain text would be read differently by an older version
  if (!doc.is_object() || !doc.contains("type") || doc["type"] != "doc") bad("not a document");
  if (nested_deeper(doc, 100)) bad("nested too deeply");
  try {
    check_doc(doc);
    (void)out.dump();  // valid UTF-8
  } catch (const std::exception& e) {
    bad(std::string("invalid content: ") + e.what());
  }
  return out;
}

json clean_card(const json& v) {
  if (!v.contains("reviews") || !v["reviews"].is_array() || v["reviews"].size() > 20'000) bad("reviews are missing");
  std::map<int64_t, int64_t> log;
  for (const auto& r : v["reviews"]) {
    if (!r.is_array() || r.size() != 2 || !r[0].is_number_integer() || !r[1].is_number_integer()) bad("invalid review");
    const int64_t ts = r[0].get<int64_t>(), rating = r[1].get<int64_t>();
    if (ts <= 0 || ts > now_ms() + 86'400'000 || rating < 1 || rating > 4) bad("invalid review");
    log.emplace(ts, rating);
  }
  json reviews = json::array();
  for (const auto& [ts, rating] : log) reviews.push_back({ts, rating});
  if (!v.contains("state") || !v["state"].is_object()) bad("state is missing");
  const json& s = v["state"];
  auto count = [&](const char* key, int64_t max) {
    const int64_t n = number(s, key);
    if (n < 0 || n > max) bad(std::string(key) + " is out of range");
    return n;
  };
  return {{"reviews", reviews},
          {"state",
           {{"state", count("state", 3)}, {"stability", real(s.value("stability", json()), 0, 1e6)}, {"difficulty", real(s.value("difficulty", json()), 0, 10)},
            {"due", count("due", now_ms() + kCentury)}, {"last_review", count("last_review", now_ms() + 86'400'000)}, {"reps", count("reps", 1'000'000)},
            {"lapses", count("lapses", 1'000'000)}}}};
}

}  // namespace

bool is_file_name(const std::string& n) {
  if (n.empty() || n.size() > 200 || n[0] == '.' || n.back() == '.' || n.back() == ' ') return false;
  for (unsigned char c : n)
    if (c < 0x20 || c == 0x7f || std::string("/\\:*?\"<>|").find(static_cast<char>(c)) != std::string::npos) return false;
  const size_t dot = n.rfind('.');
  if (dot == std::string::npos) return false;
  std::string ext = n.substr(dot);
  for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  static const std::set<std::string> allowed = {".png", ".jpg", ".jpeg", ".gif", ".webp", ".avif", ".pdf"};
  if (!allowed.count(ext)) return false;
  return Vault::no_device(n) == n;
}

// What has attachments, and the field its text is in.
const char* text_of(const std::string& key) { return key.rfind("note:", 0) == 0 ? "content" : key.rfind("canvas:", 0) == 0 ? "text" : nullptr; }

SyncApply::SyncApply(Service& svc, SyncStore& store, CanvasFiles* canvases) : svc_(svc), store_(store), canvases_(canvases) {
  if (canvases_) store_.canvas_text = [this](const std::string& path) { return canvases_->text(path); };
}

bool SyncApply::write_canvas(const std::string& path, const std::optional<std::string>& before, const std::optional<std::string>& after) {
  if (!canvases_ || !canvases_->replace(path, before, after)) return false;
  // At once: deleted before the next look at the files, nobody would notice that it had been there.
  store_.wrote_canvas(path, after ? Sha256::of(*after) : "");
  return true;
}

void SyncApply::see_canvases() {
  if (!canvases_) return;
  if (const auto now = canvases_->all())
    store_.see_canvases(paths::str(fs::absolute(svc_.vault_.attachments().parent_path())), *now, [&](const std::string& path) { return canvases_->missing(path); });
}

json SyncApply::clean(const std::string& key, const json& v) {
  const std::string kind = split_key(key).first;
  if (v.is_null()) return nullptr;
  if (!v.is_object()) bad("object expected");
  if (kind == "note") return clean_note(v);
  if (kind == "card") return clean_card(v);
  if (kind == "canvas") {
    json out = {{"text", text(v, "text", kMaxNote)}};
    if (CanvasFiles::parsed(out["text"]).is_discarded()) bad("not a canvas");
    if (!json::accept(out.dump(-1, ' ', false, json::error_handler_t::replace)) || SyncStore::hash(key, out) != SyncStore::hash(key, v)) bad("invalid text");
    return out;
  }
  if (kind == "explain") {
    if (!v.contains("attempts") || !v["attempts"].is_array() || v["attempts"].size() > 20'000) bad("attempts are missing");
    std::map<int64_t, double> log;
    for (const auto& a : v["attempts"]) {
      if (!a.is_array() || a.size() != 2 || !a[0].is_number_integer()) bad("invalid attempt");
      // The time is what an attempt is known by, so it stays, also if the clock there is ahead.
      const int64_t ts = a[0].get<int64_t>();
      if (ts <= 0 || ts > now_ms() + 86'400'000) bad("invalid attempt");
      log.emplace(ts, real(a[1], 0, 1));
    }
    json out = json::array();
    for (const auto& [ts, score] : log) out.push_back({ts, score});
    return {{"attempts", out}};
  }
  if (kind == "exam") {
    if (!v.contains("notes") || !v["notes"].is_array() || v["notes"].size() > 100'000) bad("notes are missing");
    std::set<std::string> notes;
    for (const auto& n : v["notes"]) {
      if (!n.is_string() || !is_uid(n.get<std::string>())) bad("invalid note id");
      notes.insert(n.get<std::string>());
    }
    const int64_t date = number(v, "date");
    if (date < 0 || date > 253'402'300'799'000) bad("invalid date");  // year 9999
    json out = {{"name", text(v, "name", 1000)}, {"date", date}, {"notes", notes}};
    if (!json::accept(out.dump(-1, ' ', false, json::error_handler_t::replace))) bad("invalid text");
    return out;
  }
  return {{"color", text(v, "color", 32)}, {"icon", text(v, "icon", 32)}};
}

// ---- writing notes ------------------------------------------------------------------------

json SyncApply::item(const std::string& key, const SyncThing& t) {
  json i = {{"key", key}, {"at", t.at}, {"stamp", t.stamp}, {"value", t.value}};
  if (const char* field = text_of(key); field && t.value.is_object() && t.value.contains(field)) {
    if (t.value[field].get_ref<const std::string&>().size() > kMaxNote) return {{"key", key}, {"at", t.at}, {"too_large", true}};
    i["files"] = file_list(key, t.value[field]);
  }
  return i;
}

// `follow`: this side now has what the partner has. Otherwise something of our own is in it that still has to be sent.
bool SyncApply::put_note(const std::string& uid, const json& v, const SyncThing& old, const std::string& peer, const SyncBase* base, bool follow) {
  const std::string folder = v["folder"], trash = old.value.is_null() ? store_.trash_file(uid) : "";
  // The folder first: stopped in between, it looks like a move both sides made.
  if (old.value.is_object() && old.value["folder"] != folder)
    if (const int64_t id = store_.note_id(uid)) svc_.follow_template(id, [&] { svc_.vault_.export_note(id, folder); });
  const auto written = store_.write_note(uid, v, old.version, peer, base);
  if (!written) return false;
  const auto [id, version] = *written;
  if (old.value.is_null()) svc_.vault_.restore_note(id, folder, trash);
  else if (version != old.version) svc_.follow_template(id, [&, id = id] { svc_.vault_.export_note(id); });
  if (version != old.version) svc_.semantic_.note_changed(id);
  if (base && follow) {
    // The value may look a little different here (a folder name this system does not allow). That is no change of ours.
    const SyncThing now = store_.read("note:" + uid);
    if (now.version == version && now.value.is_object() && now.value["folder"] == v["folder"] && now.hash != base->mine)
      store_.set_base(peer, "note:" + uid, SyncBase{now.hash, base->theirs, now.value});
  }
  return true;
}

void SyncApply::drop_note(const std::string& uid) {
  const int64_t id = store_.note_id(uid);
  if (!id) return;
  svc_.store_.remove(id, svc_.vault_.remove_note(id));
  svc_.semantic_.note_removed(id);
}

namespace {
bool usable(const std::string& key) {
  try {
    split_key(key);
    return true;
  } catch (const std::invalid_argument&) {
    return false;
  }
}
}  // namespace

// ---- taking something over ------------------------------------------------------------------

void SyncApply::take(Partner& p, const json& raw) {
  if (!raw.is_object() || !raw.contains("key") || !raw["key"].is_string()) bad("invalid item");
  const std::string key = raw["key"];
  if (!usable(key)) {  // a name this system cannot store; the others are still taken
    std::cerr << "sync: something with an unusable key was left out\n";
    return;
  }
  const std::string kind = split_key(key).first;
  if (raw.value("too_large", json()) == true) return store_.set_problem(p.id, key, "too_large");
  json value;
  try {
    value = clean(key, raw.value("value", json()));
  } catch (const std::invalid_argument& e) {
    std::cerr << "sync: " << key.substr(0, 40) << " not taken over: " << e.what() << "\n";
    return store_.set_problem(p.id, key, "invalid");
  }
  const int64_t at = raw.contains("at") && raw["at"].is_number_integer() ? past(raw["at"].get<int64_t>()) : 0, stamp = stamp_of(raw);
  bool known = false;  // their state counts as seen, but only now that everything is written
  if (kind == "note") known = take_note(p, key, value, at, stamp, raw.value("files", json::array()));
  else if (kind == "canvas") {
    if (!canvases_) return;
    if (const json now = store_.read(key).value; now.is_object() && !now.contains("text")) return store_.set_problem(p.id, key, "invalid");
    known = take_canvas(p, key, value, at, stamp, raw.value("files", json::array()));
  } else if (kind == "card" || kind == "explain") take_log(p, key, value);
  else known = take_record(p, key, value, at, stamp);
  if (known) store_.adopt(key, SyncStore::hash(key, value), stamp);
  store_.set_problem(p.id, key, "");
}

bool SyncApply::take_note(Partner& p, const std::string& key, json theirs, int64_t at, int64_t stamp, const json& files) {
  const std::string uid = split_key(key).second, their_hash = SyncStore::hash(key, theirs);
  if (theirs.is_object()) {
    // nothing new: the usual echo of what we sent
    if (const auto b = store_.base(p.id, key); b && b->theirs == their_hash) return false;
    theirs["content"] = fetch_files(p, key, theirs["content"], files);
  }
  // Everything is decided again if the note changes while we look at it.
  for (int attempt = 0; attempt < 10; ++attempt) {
    const SyncThing ours = store_.read(key);
    const auto base = store_.base(p.id, key);
    if (base && base->theirs == their_hash) return false;
    const SyncBase same{their_hash, their_hash, theirs};
    const bool unchanged = base && ours.hash == base->mine;
    // Theirs is what ours came from, by way of a third device: ours is the newer one.
    if (unchanged && ours.hash != their_hash && !p.keep_deleted && store_.left_behind(key, ours, their_hash, stamp)) {
      store_.set_base(p.id, key, theirs.is_null() ? std::nullopt : std::optional(same));
      return store_.set_todo(p.id, key, true), false;
    }
    if (ours.hash == their_hash) {
      store_.set_base(p.id, key, theirs.is_null() ? std::nullopt : std::optional(same));
      return store_.set_todo(p.id, key, false), true;
    }
    if (theirs.is_null()) {
      if (unchanged && !p.keep_deleted) {
        if (!p.allow_deleted && ++p.deleted >= kAskMin && p.deleted * kAskShare > p.notes_before) throw TooManyDeleted{};
        drop_note(uid);
        return store_.set_base(p.id, key, std::nullopt), true;
      }
      // changed here, deleted there: the change wins and the note goes back
      store_.set_base(p.id, key, std::nullopt);
      return store_.set_todo(p.id, key, true), true;
    }
    const std::string title = theirs["title"], folder = theirs["folder"], content = theirs["content"];
    const auto parsed = [](const json& v) { return parse_content(v["content"].get<std::string>()); };
    const SyncBase follow{their_hash, their_hash, theirs};
    // a picture got another name here, as its own is taken: the partner has to hear of it
    const bool ours_now = SyncStore::hash(key, theirs) != their_hash;
    if (ours.value.is_null()) {
      if (!base) {
        // Both started from a copy of the same folder: the same file is one note, even if both gave it an id of their own.
        const std::string twin = store_.twin(title, folder);
        if (!twin.empty()) {
          const SyncThing t = store_.read("note:" + twin);
          if (t.value.is_object() && !store_.base(p.id, "note:" + twin) && doc_to_markdown(parsed(t.value)) == doc_to_markdown(parsed(theirs)) &&
              p.ask({{"op", "known"}, {"uids", {twin}}})["known"].empty()) {
            store_.change_uid(twin, uid);
            if (on_uid_changed) on_uid_changed(twin, uid);
            continue;
          }
        }
      }
      if (put_note(uid, theirs, ours, p.id, &follow, !ours_now)) return store_.set_todo(p.id, key, ours_now), true;
      continue;
    }
    bool take_theirs = unchanged, keep_ours = false;
    json from = base ? base->value : json();  // what both changes are based on
    if (!base) {
      const std::string our_title = ours.value["title"], our_content = ours.value["content"];
      // Met before the last common state was lost (a backup was restored, connected anew): whoever has the
      // other text among its earlier versions is ahead.
      if (our_title == title && (merge::same(parsed(ours.value), parsed(theirs)) || doc_to_markdown(parsed(ours.value)) == doc_to_markdown(parsed(theirs)))) take_theirs = true;
      else if (const auto t = common_text(p, key, ours, theirs, 0)) {
        if (t->hash == SyncStore::text_hash(title, content)) keep_ours = true;
        else if (t->hash == SyncStore::text_hash(our_title, our_content)) take_theirs = true;
        else from = {{"title", t->title}, {"content", t->content}, {"folder", nullptr}};  // nobody knows where it was
      }
    }
    if (take_theirs) {
      if (put_note(uid, theirs, ours, p.id, &follow, !ours_now)) return store_.set_todo(p.id, key, ours_now), true;
      continue;
    }
    if (!keep_ours) {
      if (base && from.is_object())
        if (const auto t = common_text(p, key, ours, theirs, base->at)) from["title"] = t->title, from["content"] = t->content;
      if (from.is_object()) {
        if (const auto m = merged(p, from, ours, theirs, at)) {
          if (!put_note(uid, *m, ours, p.id, &follow, false)) continue;
          return store_.set_todo(p.id, key, true), true;
        }
      }
      // Not certain: both stay, theirs as a note of its own. Its id follows from the text, so that a repetition makes no third one.
      const std::string copy = Sha256::of(uid + their_hash).substr(0, 32);
      json second = theirs;
      std::string name = title.substr(0, 900);
      while (name.size() < title.size() && !name.empty() && (static_cast<unsigned char>(title[name.size()]) & 0xC0) == 0x80) name.pop_back();  // whole characters
      second["title"] = name + (name.empty() ? "" : " ") + "(" + p.name + ")";
      if (const SyncThing there = store_.read("note:" + copy); there.value.is_null() && !put_note(copy, second, there, "", nullptr, false)) continue;
      store_.mark_copy(copy);
      ++p.conflicts;
    }
    store_.set_base(p.id, key, follow);
    return store_.set_todo(p.id, key, true), true;
  }
  throw std::runtime_error("the note keeps changing");
}

std::optional<SyncText> SyncApply::common_text(Partner& p, const std::string& key, const SyncThing& ours, const json& theirs, int64_t since) {
  const auto hash_of = [](const json& v) { return SyncStore::text_hash(v["title"], v["content"]); };
  auto texts = store_.earlier(split_key(key).second, since);
  texts.insert(texts.begin(), {0, hash_of(ours.value), ours.value["title"], ours.value["content"]});
  const std::string their_hash = hash_of(theirs);
  json hashes = json::array();
  for (const auto& t : texts)
    if (hashes.size() < 1000) hashes.push_back(t.hash);
  const json had = p.ask({{"op", "had"}, {"key", key}, {"hashes", hashes}})["had"];
  if (!had.is_array()) bad("invalid answer");
  for (auto& t : texts)
    if (t.hash == their_hash || std::find(had.begin(), had.end(), json(t.hash)) != had.end()) return std::move(t);
  return std::nullopt;
}

std::optional<json> SyncApply::merged(Partner& p, const json& base, const SyncThing& ours, const json& theirs, int64_t at) {
  if (!base.is_object() || !base.contains("content")) return std::nullopt;
  const auto parsed = [](const json& v) { return parse_content(v["content"].get<std::string>()); };
  const bool theirs_newer = at > ours.at;
  const auto doc = merge::documents(parsed(base), parsed(ours.value), parsed(theirs), theirs_newer);
  if (!doc) return std::nullopt;
  json out = ours.value;
  for (const char* k : {"title", "folder"}) {
    const json &b = base[k], &l = ours.value[k], &r = theirs[k];
    out[k] = l == r || r == b ? l : l == b ? r : theirs_newer ? r : l;
  }
  out["content"] = doc->doc.dump(-1, ' ', false, json::error_handler_t::replace);
  out["updated"] = std::max(ours.value["updated"].get<int64_t>(), theirs["updated"].get<int64_t>());
  try {
    out = clean("note:" + std::string(32, '0'), out);
  } catch (const std::invalid_argument&) {
    return std::nullopt;  // for example too deep by now
  }
  p.conflicts += doc->conflicts;
  return out;
}

// Like a note, but a file: known by its path, merged by card, and a second version is a file beside it.
bool SyncApply::take_canvas(Partner& p, const std::string& key, json theirs, int64_t at, int64_t stamp, const json& files) {
  const std::string path = split_key(key).second, their_hash = SyncStore::hash(key, theirs);
  if (const auto b = store_.base(p.id, key); b && b->theirs == their_hash) return false;
  if (theirs.is_object()) theirs["text"] = fetch_files(p, key, theirs["text"], files);
  const bool renamed_here = theirs.is_object() && SyncStore::hash(key, theirs) != their_hash;  // see take_note
  for (int attempt = 0; attempt < 10; ++attempt) {
    const SyncThing ours = store_.read(key);
    const auto base = store_.base(p.id, key);
    if (ours.value.is_object() && !ours.value.contains("text")) throw std::runtime_error("a canvas cannot be read");
    const std::optional<std::string> mine = ours.value.is_object() ? std::optional(ours.value["text"].get<std::string>()) : std::nullopt;
    const auto done = [&](bool ours_too) {
      store_.set_base(p.id, key, theirs.is_null() ? std::nullopt : std::optional(SyncBase{their_hash, their_hash, theirs}));
      store_.set_todo(p.id, key, ours_too);
      return true;
    };
    const bool unchanged = base && ours.hash == base->mine;
    if (unchanged && ours.hash != their_hash && !p.keep_deleted && store_.left_behind(key, ours, their_hash, stamp)) return done(true), false;  // see take_note
    if (ours.hash == their_hash) return done(false);
    if (theirs.is_null()) {
      if (!unchanged || p.keep_deleted) return done(true);  // changed here, deleted there: it goes back
      if (!p.allow_deleted && ++p.deleted >= kAskMin && p.deleted * kAskShare > p.notes_before) throw TooManyDeleted{};
      if (write_canvas(path, mine, std::nullopt)) return done(false);
      continue;
    }
    const std::string text = theirs["text"];
    if (!mine || unchanged || (!base && sync_canvas::same(*mine, text))) {
      if (write_canvas(path, mine, text)) return done(renamed_here);
      continue;
    }
    std::string result = *mine, second;
    const auto m = base && base->value.is_object() ? sync_canvas::merge(base->value.value("text", ""), *mine, text, at > ours.at) : std::nullopt;
    if (m) result = m->text;
    if (!m || m->conflict) second = text;
    if (result.size() > kMaxNote) result = *mine, second = text;
    // The other version first: stopped in between, it is there once more, never lost.
    if (!second.empty()) store_.mark_copy("canvas:" + canvases_->add_beside(path, p.name, second)), ++p.conflicts;
    if (result != *mine && !write_canvas(path, mine, result)) continue;
    return done(true);
  }
  throw std::runtime_error("the canvas keeps changing");
}

// Exams and folder colours: small records with a few fields.
bool SyncApply::take_record(Partner& p, const std::string& key, const json& theirs, int64_t at, int64_t stamp) {
  const std::string their_hash = SyncStore::hash(key, theirs);
  const bool exam = key.rfind("exam:", 0) == 0;
  auto write = [&](const json& v, const std::string& expect) { return exam ? store_.write_exam(key, v, expect) : store_.write_meta(key, v, expect); };
  for (int attempt = 0; attempt < 10; ++attempt) {
    const SyncThing ours = store_.read(key);
    const auto base = store_.base(p.id, key);
    if (base && base->theirs == their_hash) return false;
    json result = theirs;
    const bool unchanged = base && ours.hash == base->mine;
    const bool behind = unchanged && ours.hash != their_hash && store_.left_behind(key, ours, their_hash, stamp);  // see take_note
    if (behind) result = ours.value;
    if (ours.hash != their_hash && !unchanged) {
      if (theirs.is_null()) result = ours.value;  // changed here, deleted there
      else if (ours.value.is_object()) {
        const json none = json::object(), &b = base && base->value.is_object() ? base->value : none;
        for (const auto& [k, r] : theirs.items()) {
          const json &l = ours.value[k], old = b.value(k, json());
          if (k != "notes") {
            result[k] = l == r || r == old ? l : l == old ? r : at > ours.at ? r : l;
            continue;
          }
          const auto ls = l.get<std::set<std::string>>(), rs = r.get<std::set<std::string>>();
          const auto bs = old.is_array() ? old.get<std::set<std::string>>() : std::set<std::string>{};
          std::set<std::string> all;
          for (const auto& n : ls)
            if (rs.count(n) || !bs.count(n)) all.insert(n);
          for (const auto& n : rs)
            if (ls.count(n) || !bs.count(n)) all.insert(n);
          result[k] = all;
        }
      }
    }
    const std::string hash = SyncStore::hash(key, result);
    if (hash != ours.hash && !write(result, ours.hash)) continue;
    store_.set_base(p.id, key, theirs.is_null() ? std::nullopt : std::optional(SyncBase{their_hash, their_hash, theirs}));
    return store_.set_todo(p.id, key, hash != their_hash), !behind;
  }
  throw std::runtime_error("the record keeps changing");
}

// Reviews and attempts are only ever added, so there is nothing to decide.
void SyncApply::take_log(Partner& p, const std::string& key, const json& theirs) {
  if (theirs.is_null()) return;
  const std::string their_hash = SyncStore::hash(key, theirs);
  if (const auto b = store_.base(p.id, key); b && b->theirs == their_hash) return;
  if (key.rfind("card:", 0) == 0) store_.merge_card(key, theirs, svc_.fsrs_params());
  else store_.merge_explain(key, theirs);
  const std::string now = store_.read(key).hash;
  store_.set_base(p.id, key, SyncBase{now == their_hash ? now : "", their_hash, nullptr});
  store_.set_todo(p.id, key, now != their_hash && !now.empty());
}

// ---- sending ------------------------------------------------------------------------------------

int SyncApply::would_delete(const std::string& peer, const json& keys) {
  int n = 0;
  if (!keys.is_array()) return 0;
  for (const auto& k : keys) {
    if (!k.is_string() || !text_of(k)) bad("invalid key");
    const std::string key = k;
    if (!usable(key)) continue;
    const auto base = store_.base(peer, key);
    if (base && store_.read(key).hash == base->mine) ++n;
  }
  return n;
}

std::vector<std::string> SyncApply::deleted_here(const std::string& peer, int64_t after, int64_t until) {
  std::vector<std::string> out;
  for (const auto& c : store_.changes(SyncStore::Kind::Notes, after, until, INT32_MAX))
    if (c.gone && usable(c.key) && store_.base(peer, c.key) && store_.read(c.key).value.is_null()) out.push_back(c.key);
  return out;
}

int SyncApply::send(Partner& p, int64_t after, int64_t until, const std::function<void(int, int)>& progress) {
  std::vector<std::string> keys;
  std::set<std::string> seen;
  auto add = [&](const std::string& k) { if (usable(k) && seen.insert(k).second) keys.push_back(k); };
  // notes first: reviews and exams refer to them
  for (const auto kind : {SyncStore::Kind::Notes, SyncStore::Kind::Rest})
    for (const auto& c : store_.changes(kind, after, until, INT32_MAX)) add(c.key);
  for (const auto& k : store_.todo(p.id)) add(k);

  int sent = 0, done = 0;
  const int total = static_cast<int>(keys.size());
  for (int pass = 0; pass < 4 && !keys.empty(); ++pass) {
    std::vector<std::string> again;
    json items = json::array();
    std::map<std::string, SyncThing> things;
    size_t size = 0;
    auto flush = [&] {
      if (items.empty()) return;
      const json results = p.ask({{"op", "push"}, {"items", items}})["results"];
      if (!results.is_array() || results.size() != items.size()) bad("invalid answer");
      for (size_t i = 0; i < items.size(); ++i) {
        const std::string key = items[i]["key"];
        const json& r = results[i];
        const SyncThing& t = things[key];
        if (r.is_object() && r.contains("hash") && r["hash"].is_string()) {
          const std::string hash = r["hash"];
          if (t.value.is_null()) store_.set_base(p.id, key, std::nullopt);
          else store_.set_base(p.id, key, SyncBase{t.hash, hash, key.rfind("card:", 0) == 0 || key.rfind("explain:", 0) == 0 ? json() : t.value});
          store_.set_todo(p.id, key, false);
          store_.set_problem(p.id, key, "");
          ++sent;
        } else if (r.is_object() && r.contains("have") && r["have"].is_object() && r["have"].value("key", json()) == key) {
          // `newer`: it did not change there, but came after what we sent. So the partner's state is news after all.
          if (r.value("newer", json()) == true) store_.set_base(p.id, key, SyncBase{t.hash, "told", store_.base(p.id, key).value_or(SyncBase{}).value});
          take(p, r["have"]);  // it changed there in the meantime
          again.push_back(key);
        } else {
          store_.set_problem(p.id, key, "refused");
          store_.set_todo(p.id, key, false);
        }
      }
      items = json::array();
      things.clear();
      size = 0;
    };
    for (const auto& key : keys) {
      if (pass == 0 && ++done % 20 == 0) progress(done, total);
      SyncThing t = store_.read(key);
      const auto base = store_.base(p.id, key);
      if (t.value.is_object() && t.value.contains("unreadable")) {
        store_.set_problem(p.id, key, "invalid");
        store_.set_todo(p.id, key, true);
        continue;
      }
      if (base ? base->mine == t.hash : t.value.is_null()) {
        store_.set_todo(p.id, key, false);
        continue;
      }
      if (t.value.is_null() && (key.rfind("card:", 0) == 0 || key.rfind("explain:", 0) == 0)) continue;
      if (const char* field = text_of(key); field && t.value.is_object()) {
        if (t.value[field].get_ref<const std::string&>().size() > kMaxNote) {
          store_.set_problem(p.id, key, "too_large");
          continue;
        }
        offer_files(p, key, t);
      }
      size += t.value.dump(-1, ' ', false, json::error_handler_t::replace).size();
      items.push_back({{"key", key}, {"at", t.at}, {"stamp", t.stamp}, {"expect", base ? base->theirs : ""}, {"value", t.value}});
      things[key] = t;
      if (size > kMaxPage || items.size() >= 200) flush();
    }
    flush();
    keys = again;
  }
  for (const auto& k : keys) store_.set_todo(p.id, k, true);  // both are writing right now; next time
  return sent;
}

// ---- the side that is asked ---------------------------------------------------------------------------

// The same directory, maybe spelled in another way: some systems do not tell "Uni" from "uni".
bool SyncApply::same_folder(const std::string& a, const std::string& b) {
  const fs::path root = svc_.vault_.attachments().parent_path();
  std::error_code ec;
  return a == b || fs::equivalent(root / paths::from(a), root / paths::from(b), ec);
}

json SyncApply::accept(const json& i) {
  if (!i.is_object() || !i.contains("key") || !i["key"].is_string() || !i.contains("expect") || !i["expect"].is_string()) return {{"error", "invalid"}};
  const std::string key = i["key"], expect = i["expect"];
  json v;
  try {
    v = clean(key, i.value("value", json()));
  } catch (const std::invalid_argument& e) {
    std::cerr << "sync: " << key.substr(0, 40) << " refused: " << e.what() << "\n";
    return {{"error", "invalid"}};
  }
  const std::string kind = split_key(key).first;
  if (kind == "card" || kind == "explain") {
    if (v.is_null()) return {{"error", "invalid"}};
    if (kind == "card") store_.merge_card(key, v, svc_.fsrs_params());
    else store_.merge_explain(key, v);
    const SyncThing now = store_.read(key);
    // the note may be gone here; what cannot be stored counts as seen
    return {{"hash", now.hash.empty() ? SyncStore::hash(key, v) : now.hash}};
  }
  const std::string wanted = SyncStore::hash(key, v);
  for (int attempt = 0; attempt < 5; ++attempt) {
    const SyncThing ours = store_.read(key);
    if (ours.hash == wanted) return store_.adopt(key, wanted, stamp_of(i)), json{{"hash", wanted}};
    if (ours.hash != expect) return {{"have", item(key, ours)}};
    // Still what the partner thinks, but only because we came back to it after having had what it sends.
    if (store_.left_behind(key, ours, wanted, stamp_of(i))) return {{"have", item(key, ours)}, {"newer", true}};
    bool ok = true;
    if (kind == "exam") ok = store_.write_exam(key, v, expect);
    else if (kind == "meta") ok = store_.write_meta(key, v, expect);
    else if (kind == "canvas") ok = write_canvas(split_key(key).second, ours.value.is_null() ? std::nullopt : std::optional(ours.value.value("text", "")),
                                                                    v.is_null() ? std::nullopt : std::optional(v["text"].get<std::string>()));
    else if (v.is_null()) drop_note(split_key(key).second);
    else ok = put_note(split_key(key).second, v, ours, "", nullptr, true);
    if (!ok) continue;
    store_.adopt(key, wanted, stamp_of(i));
    // Written by somebody else a moment later? Then this is not the answer to what was sent.
    const SyncThing now = store_.read(key);
    if (kind == "note" && v.is_object() && now.value.is_object() && now.value["title"] == v["title"] && now.value["content"] == v["content"] && same_folder(now.value["folder"], v["folder"])) return {{"hash", now.hash}};
    return {{"hash", wanted}};
  }
  return {{"have", item(key, store_.read(key))}};
}

json SyncApply::unlike() {
  json rows = json::array();
  for (const auto& u : svc_.store_.unlike()) rows.push_back({u.a, u.b, u.active, u.at});
  return rows;
}

void SyncApply::take_unlike(const json& rows) {
  if (!rows.is_array() || rows.size() > 100'000) bad("invalid pairs");
  std::vector<Unlike> pairs;
  for (const auto& r : rows) {
    if (!r.is_array() || r.size() != 4 || !r[0].is_string() || !r[1].is_string() || !r[2].is_boolean() || !r[3].is_number_integer()) bad("invalid pair");
    // The time may be ahead of this clock: changing the pair here always makes it later (NoteStore::set_unlike).
    Unlike u{r[0], r[1], r[2], std::clamp<int64_t>(r[3].get<int64_t>(), 0, 253'402'300'799'000)};
    if (!is_uid(u.a) || !is_uid(u.b) || u.a >= u.b) bad("invalid pair");
    pairs.push_back(std::move(u));
  }
  if (svc_.store_.merge_unlike(pairs)) svc_.semantic_.unlike_changed(true);
}

json SyncApply::answer(const std::string& peer, const json& q) {
  const std::string op = text(q, "op", 20);
  auto list = [&](const char* key, size_t max) -> const json& {
    if (!q.contains(key) || !q[key].is_array() || q[key].size() > max) bad(std::string(key) + " is missing");
    return q[key];
  };
  auto uids = [&](const char* key) {
    std::vector<std::string> out;
    for (const auto& u : list(key, 1000)) {
      if (!u.is_string() || !is_uid(u.get<std::string>())) bad("invalid id");
      out.push_back(u);
    }
    return out;
  };
  if (op == "pull") {
    const auto kind = text(q, "kind", 10) == "notes" ? SyncStore::Kind::Notes : SyncStore::Kind::Rest;
    int64_t after = number(q, "after");
    const int64_t until = std::min(number(q, "until"), store_.last_seq());
    json items = json::array();
    size_t size = 0;
    const auto changes = store_.changes(kind, after, until, 500);
    bool more = changes.size() == 500;
    for (const auto& c : changes) {
      try {
        const SyncThing t = store_.read(c.key);
        // the partner sent us exactly this itself
        if (const auto b = store_.base(peer, c.key); b && b->mine == t.hash) {
          after = c.seq;
          continue;
        }
        store_.handed_out(peer, c.key, t);
        json i = item(c.key, t);
        size += i.dump(-1, ' ', false, json::error_handler_t::replace).size();
        items.push_back(std::move(i));
      } catch (const std::invalid_argument&) {
        // a colour of a folder with a name that cannot be sent
      }
      after = c.seq;
      if (size > kMaxPage && &c != &changes.back()) {
        more = true;
        break;
      }
    }
    return {{"items", items}, {"next", more ? after : std::max(after, until)}, {"more", more}};
  }
  if (op == "gone") {
    json out = json::array();
    for (const auto& c : store_.changes(SyncStore::Kind::Notes, number(q, "after"), number(q, "until"), INT32_MAX))
      if (c.gone) out.push_back(c.key);
    return {{"keys", out}};
  }
  if (op == "get") {
    json items = json::array();
    size_t size = 0;
    for (const auto& k : list("keys", 200)) {
      if (!k.is_string()) bad("invalid key");
      const SyncThing t = store_.read(k);
      store_.handed_out(peer, k, t);
      items.push_back(item(k, t));
      size += items.back().dump(-1, ' ', false, json::error_handler_t::replace).size();
      if (size > kMaxPage) break;
    }
    return {{"items", items}};
  }
  if (op == "known") {
    json known = json::array();
    for (const auto& u : uids("uids"))
      if (store_.note_id(u)) known.push_back(u);
    return {{"known", known}};
  }
  if (op == "had") {
    const auto [kind, uid] = split_key(text(q, "key", 100));
    if (kind != "note") bad("only notes have earlier texts");
    std::set<std::string> mine;
    for (const auto& t : store_.earlier(uid)) mine.insert(t.hash);
    json had = json::array();
    for (const auto& h : list("hashes", 1000))
      if (h.is_string() && mine.count(h.get<std::string>())) had.push_back(h);
    return {{"had", had}};
  }
  if (op == "push") {
    json results = json::array();
    for (const auto& i : list("items", 200)) {
      json r;
      try {
        r = accept(i);
        if (r.contains("have")) store_.handed_out(peer, i["key"], store_.read(i["key"]));
        if (r.contains("hash")) {
          const std::string key = i["key"], hash = r["hash"];
          const bool note = text_of(key) != nullptr;
          const json value = clean(key, i.value("value", json()));
          const bool known = SyncStore::hash(key, value) == hash || note;
          store_.set_base(peer, key, known && !hash.empty() ? std::optional(SyncBase{hash, hash, note ? value : json()}) : std::nullopt);
        }
      } catch (const std::invalid_argument&) {
        r = {{"error", "invalid"}};
      } catch (const json::exception&) {
        r = {{"error", "invalid"}};
      }
      results.push_back(std::move(r));
    }
    return {{"results", results}};
  }
  if (op == "unlike") {
    take_unlike(q.value("pairs", json()));
    return {{"pairs", unlike()}};
  }
  if (op == "folders") return folders(number(q, "after"), number(q, "until"));
  if (op == "set_folders") {
    take_folders(q);
    return {{"ok", true}};
  }
  if (op == "links") {
    for (int64_t id : store_.resolve_links()) svc_.vault_.export_note(id);
    return {{"ok", true}};
  }
  if (op == "files") {
    json out = json::array();
    for (const auto& n : list("names", 1000)) {
      const auto f = n.is_string() ? file(n.get<std::string>()) : std::nullopt;
      out.push_back(f ? json{{"size", f->size}, {"sha", f->sha}} : json(nullptr));
    }
    return {{"files", out}};
  }
  if (op == "file") {
    const std::string name = text(q, "name", 200);
    const int64_t offset = number(q, "offset");
    const auto f = file(name);
    if (!f || offset < 0 || offset > f->size) return {{"size", -1}, {"data", ""}};
    std::ifstream in(svc_.vault_.attachments() / paths::from(name), std::ios::binary);
    in.seekg(offset);
    std::string part(static_cast<size_t>(std::min<int64_t>(kFilePart, f->size - offset)), '\0');
    in.read(part.data(), static_cast<std::streamsize>(part.size()));
    part.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
    return {{"size", f->size}, {"data", secrets::base64_encode(part)}};
  }
  if (op == "put_file") {
    const std::string name = text(q, "name", 200), sha = text(q, "sha", 64), data = secrets::base64_decode(text(q, "data", 2 * kFilePart));
    const int64_t size = number(q, "size"), offset = number(q, "offset");
    if (!is_file_name(name) || size < 0 || size > static_cast<int64_t>(kMaxFile)) bad("this file is not accepted");
    std::lock_guard lock(files_mu_);
    Upload& u = uploads_[peer];
    if (offset == 0) u = {name, sha, "", size};
    if (u.name != name || u.sha != sha || u.size != size || static_cast<int64_t>(u.data.size()) != offset || offset + static_cast<int64_t>(data.size()) > size) bad("parts of a file do not match");
    u.data += data;
    if (static_cast<int64_t>(u.data.size()) < size) return {{"done", false}};
    const Upload whole = std::move(u);
    uploads_.erase(peer);
    if (Sha256::of(whole.data) != sha) bad("the file is damaged");
    store_file(name, whole.data);
    return {{"done", true}};
  }
  bad("unknown question");
}

// ---- folders --------------------------------------------------------------------------------------------

json SyncApply::folders(int64_t after, int64_t until) {
  const auto all = svc_.vault_.folders();
  const std::set<std::string> there(all.begin(), all.end());
  std::set<std::string> make, drop;
  if (after == 0) make = there;  // the first time: also those from before there was a change log
  for (const auto& c : store_.changes(SyncStore::Kind::Folders, after, until, INT32_MAX)) {
    const json d = json::parse(c.key.substr(7), nullptr, false);
    if (!d.is_object()) continue;
    for (const char* k : {"from", "to"})
      if (const std::string f = str_attr(d, k); !f.empty()) (there.count(f) ? make : drop).insert(f);
  }
  return {{"make", make}, {"drop", drop}};
}

void SyncApply::take_folders(const json& f) {
  auto names = [&](const char* key) {
    std::vector<std::string> out;
    if (!f.contains(key) || !f[key].is_array() || f[key].size() > 10'000) bad("folders are missing");
    for (const auto& n : f[key]) {
      if (!n.is_string() || n.get<std::string>().size() > 2000) bad("invalid folder");
      const std::string clean = Vault::clean_folder(n);
      if (!clean.empty()) out.push_back(clean);
    }
    return out;
  };
  const auto make = names("make"), drop = names("drop");
  const auto all = svc_.vault_.folders();
  const std::set<std::string> there(all.begin(), all.end());
  for (const auto& n : make)
    if (!there.count(n)) svc_.create_folder(n);
  for (const auto& n : drop)
    if (there.count(n) && svc_.vault_.remove_empty_folder(n)) svc_.store_.log_folder("delete", n, "");
}

// ---- attachments -------------------------------------------------------------------------------------------

namespace {

// Calls `f` with every address of an attachment in a document; what it returns replaces the address.
void each_file(json& node, const std::function<std::string(const std::string&)>& f) {
  if (node.is_string()) {
    const std::string s = node;
    if (s.rfind("/uploads/", 0) == 0) {
      const std::string now = f(s);
      if (now != s) node = now;
    }
  } else if (node.is_array()) {
    for (auto& x : node) each_file(x, f);
  } else if (node.is_object()) {
    // addresses are attributes; what somebody wrote as text stays as it is
    for (auto& [k, v] : node.items())
      if (k != "text") each_file(v, f);
  }
}

std::string unescaped(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const auto hex = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
    if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) && hex(s[i + 2])) out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)), i += 2;
    else out += s[i];
  }
  return out;
}

std::string name_in(const std::string& url) {
  const std::string raw = url.substr(9, url.find_first_of("#?", 9) - 9);
  return unescaped(raw);
}

}  // namespace

std::vector<std::string> SyncApply::files_of(const std::string& key, const std::string& content) {
  if (key.rfind("canvas:", 0) == 0) {
    auto names = sync_canvas::files(content);
    std::erase_if(names, [](const std::string& n) { return !is_file_name(n); });
    return names;
  }
  if (content.find("/uploads/") == std::string::npos) return {};
  std::set<std::string> names;
  json doc = parse_content(content);
  each_file(doc, [&](const std::string& url) {
    if (const std::string n = name_in(url); is_file_name(n)) names.insert(n);
    return url;
  });
  return {names.begin(), names.end()};
}

std::optional<SyncApply::File> SyncApply::file(const std::string& name) {
  if (!is_file_name(name)) return std::nullopt;
  const fs::path p = svc_.vault_.attachments() / paths::from(name);
  std::error_code ec;
  if (fs::is_symlink(p, ec) || !fs::is_regular_file(p, ec)) return std::nullopt;  // a link could point at any file on the computer
  const auto size = static_cast<int64_t>(fs::file_size(p, ec));
  const auto time = static_cast<int64_t>(fs::last_write_time(p, ec).time_since_epoch().count());
  if (ec || size > static_cast<int64_t>(kMaxFile)) return std::nullopt;
  {
    std::lock_guard lock(files_mu_);
    if (auto it = known_files_.find(name); it != known_files_.end() && it->second.first == time && it->second.second.size == size) return it->second.second;
  }
  std::ifstream in(p, std::ios::binary);
  std::ostringstream data;
  data << in.rdbuf();
  const std::string bytes = data.str();
  if (static_cast<int64_t>(bytes.size()) != size) return std::nullopt;
  const File f{size, Sha256::of(bytes)};
  std::lock_guard lock(files_mu_);
  known_files_[name] = {time, f};
  return f;
}

json SyncApply::file_list(const std::string& key, const std::string& content) {
  json out = json::array();
  for (const auto& n : files_of(key, content))
    if (const auto f = file(n)) out.push_back({{"name", n}, {"size", f->size}, {"sha", f->sha}});
  return out;
}

void SyncApply::store_file(const std::string& name, const std::string& data) {
  const fs::path p = svc_.vault_.attachments() / paths::from(name);
  std::error_code ec;
  if (fs::exists(p, ec)) return;  // never over something else
  fs::path tmp = p;
  tmp += ".synapse-tmp";
  fs::remove(tmp, ec);  // see write_atomic in vault.cpp
  {
    std::ofstream out(tmp, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out.flush()) throw std::runtime_error("could not save an attachment");
  }
  fs::rename(tmp, p);
}

namespace {
// A name that says what is in it, for a file whose own name is taken by another one.
std::string other_name(const std::string& name, const std::string& sha) {
  std::string ext = name.substr(name.rfind('.'));
  for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return sha.substr(0, 16) + ext;
}

std::string renamed(const std::string& key, const std::string& content, const std::map<std::string, std::string>& names) {
  if (names.empty()) return content;
  if (key.rfind("canvas:", 0) == 0)
    return sync_canvas::rename_files(content, [&](const std::string& n) { return names.count(n) ? names.at(n) : n; });
  json doc = parse_content(content);
  each_file(doc, [&](const std::string& url) {
    const auto it = names.find(name_in(url));
    if (it == names.end()) return url;
    const size_t rest = url.find_first_of("#?", 9);
    return "/uploads/" + it->second + (rest == std::string::npos ? "" : url.substr(rest));
  });
  return doc.dump(-1, ' ', false, json::error_handler_t::replace);
}
}  // namespace

std::string SyncApply::fetch_files(Partner& p, const std::string& key, std::string content, const json& files) {
  if (!files.is_array() || files.empty()) return content;
  const auto wanted = files_of(key, content);
  std::map<std::string, std::string> names;
  for (const auto& f : files) {
    if (!f.is_object()) bad("invalid file");
    std::string name = text(f, "name", 200);
    const std::string sha = text(f, "sha", 64);
    const int64_t size = number(f, "size");
    if (std::find(wanted.begin(), wanted.end(), name) == wanted.end()) continue;
    if (size < 0 || size > static_cast<int64_t>(kMaxFile) || sha.size() != 64 || sha.find_first_not_of("0123456789abcdef") != std::string::npos) bad("invalid file");
    const std::string theirs = name;
    std::error_code ec;
    if (const auto have = file(name); have && have->sha == sha) continue;
    if (fs::exists(svc_.vault_.attachments() / paths::from(name), ec)) {
      name = other_name(name, sha);
      names[theirs] = name;
      if (const auto have = file(name); have && have->sha == sha) continue;
    }
    std::string data;
    while (static_cast<int64_t>(data.size()) < size) {
      const json part = p.ask({{"op", "file"}, {"name", theirs}, {"offset", data.size()}});
      const std::string bytes = secrets::base64_decode(text(part, "data", 2 * kFilePart));
      if (bytes.empty() || static_cast<int64_t>(data.size() + bytes.size()) > size) break;
      data += bytes;
    }
    // gone or changed there in this very moment: the note comes without it, and again when it changes
    if (Sha256::of(data) == sha) store_file(name, data);
  }
  return renamed(key, content, names);
}

void SyncApply::offer_files(Partner& p, const std::string& key, SyncThing& t) {
  const char* field = text_of(key);
  const json files = file_list(key, t.value[field]);
  if (files.empty()) return;
  json names = json::array();
  for (const auto& f : files) names.push_back(f["name"]);
  const json there = p.ask({{"op", "files"}, {"names", names}})["files"];
  if (!there.is_array() || there.size() != files.size()) bad("invalid answer");
  std::map<std::string, std::string> changed;
  for (size_t i = 0; i < files.size(); ++i) {
    std::string name = files[i]["name"];
    const std::string sha = files[i]["sha"];
    if (there[i].is_object() && there[i].value("sha", json()) == sha) continue;
    std::ifstream in(svc_.vault_.attachments() / paths::from(name), std::ios::binary);
    std::ostringstream bytes;
    bytes << in.rdbuf();
    const std::string data = bytes.str();
    if (Sha256::of(data) != sha) continue;
    if (there[i].is_object()) {
      const std::string own = other_name(name, sha);
      store_file(own, data);
      changed[name] = own;
      name = own;
    }
    size_t offset = 0;
    do {
      const std::string part = data.substr(offset, kFilePart);
      p.ask({{"op", "put_file"}, {"name", name}, {"sha", sha}, {"size", data.size()}, {"offset", offset}, {"data", secrets::base64_encode(part)}});
      offset += part.size();
    } while (offset < data.size());
  }
  if (changed.empty()) return;
  // The partner has another file of this name. Ours gets a new one, here as well.
  json v = t.value;
  v[field] = renamed(key, v[field], changed);
  if (std::string(field) == "text") {
    if (write_canvas(split_key(key).second, t.value["text"].get<std::string>(), v["text"].get<std::string>())) t = store_.read(key);
  } else if (put_note(split_key(key).second, v, t, "", nullptr, false)) t = store_.read(key);
}
