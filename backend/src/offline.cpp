#include "offline.hpp"

#include <map>
#include <set>

#include "sha256.hpp"

using json = nlohmann::json;

namespace {

std::string hashed(const std::string& key) { return Sha256::of(key).substr(0, 32); }

const json* list_of(const json& body, const char* key, size_t max) {
  if (!body.contains(key)) return nullptr;
  if (!body[key].is_array() || body[key].size() > max) throw ServiceError(400, std::string(key) + " must be a list of at most " + std::to_string(max));
  return &body[key];
}

}  // namespace

std::string card_ref(const Card& c) { return c.note_uid + "/" + hashed(c.key); }

json Offline::pack() {
  const int64_t now = now_ms();
  json out = svc_.cards_ahead(now + kDays * 86'400'000ll, kDays, kMaxCards);
  out["vault"] = sync_.offline_id();
  out["now"] = now;

  // Notes that are about to be learned come first, then those changed last
  std::set<int64_t> learned;
  for (const auto& c : out["cards"]) learned.insert(c["note_id"].get<int64_t>());
  const auto all = store_.list();
  const auto sizes = store_.content_sizes();
  json notes = json::array();
  int64_t bytes = 0;
  for (const bool wanted : {true, false})
    for (const auto& n : all) {
      if (learned.count(n.id) != wanted || notes.size() >= kMaxNotes) continue;
      const auto size = sizes.find(n.id);
      if (size == sizes.end() || bytes + size->second > kMaxNoteBytes) continue;
      bytes += size->second;
      notes.push_back({{"id", n.id}, {"title", n.title}, {"path", n.path}, {"updated_at", n.updated_at}});
    }
  out["notes"] = notes;
  return out;
}

json Offline::notes(const json& body) {
  constexpr size_t kAnswer = 2 * 1024 * 1024;
  const json* ids = list_of(body, "ids", 200);
  if (!ids) throw ServiceError(400, "ids missing");
  json out = json::array();
  size_t bytes = 0;
  for (const auto& id : *ids) {
    if (!id.is_number_integer()) throw ServiceError(400, "ids must be numbers");
    const auto n = store_.get(id.get<int64_t>());
    if (!n) continue;  // deleted meanwhile
    if (!out.empty() && bytes + n->content.size() > kAnswer) break;
    bytes += n->content.size();
    out.push_back({{"id", n->id}, {"updated_at", n->updated_at}, {"content", n->content}});
  }
  return out;
}

json Offline::deliver(const json& body) {
  const json* reviews = list_of(body, "reviews", 1000);
  const json* thoughts = list_of(body, "thoughts", 20);
  if (!body.contains("vault") || !body["vault"].is_string()) throw ServiceError(400, "vault missing");
  std::lock_guard lock(mu_);
  // learned with other notes: this computer shows a different vault now, or the address belongs to another Synapse
  if (body["vault"] != sync_.offline_id()) throw ServiceError(409, "these belong to other notes");
  const int64_t now = now_ms();
  json out = {{"now", now}, {"reviews", json::array()}, {"thoughts", json::array()}};

  // All ratings of a card together, so that it is calculated once and in the right order
  struct Group {
    std::map<int64_t, int> reviews;
    std::vector<size_t> places;
  };
  std::map<std::string, Group> cards;
  for (size_t i = 0; reviews && i < reviews->size(); i++) {
    const json& r = (*reviews)[i];
    out["reviews"].push_back("bad");
    if (!r.is_object() || !r.contains("ref") || !r["ref"].is_string() || !r.contains("at") || !r["at"].is_number_integer() || !r.contains("rating") || !r["rating"].is_number_integer()) continue;
    const std::string ref = r["ref"];
    const int64_t at = r["at"], rating = r["rating"];
    if (ref.size() != 65 || ref[32] != '/' || !is_uid(ref.substr(0, 32)) || !is_uid(ref.substr(33)) || rating < fsrs::Again || rating > fsrs::Easy) continue;
    if (at > now + kSkewMs || at < now - kOldestMs) {
      out["reviews"][i] = "time";
      continue;
    }
    auto& g = cards[ref];
    g.reviews.emplace(at, static_cast<int>(rating));
    g.places.push_back(i);
  }
  std::string note;
  std::map<std::string, std::string> keys;  // of `note`; the refs of one note are next to each other
  const auto params = svc_.fsrs_params();
  for (const auto& [ref, g] : cards) {
    if (ref.substr(0, 32) != note) {
      note = ref.substr(0, 32);
      keys.clear();
      for (const auto& k : sync_.card_keys(note)) keys.emplace(hashed(k), k);
    }
    const auto key = keys.find(ref.substr(33));
    const bool there = key != keys.end() && sync_.add_reviews(note, key->second, g.reviews, params);
    for (const size_t i : g.places) out["reviews"][i] = there ? "ok" : "gone";
  }

  for (size_t i = 0; thoughts && i < thoughts->size(); i++) {
    const json& t = (*thoughts)[i];
    json status = {{"status", "bad"}};
    if (t.is_object() && t.contains("id") && t["id"].is_string() && is_uid(t["id"].get<std::string>()) && t.contains("text")) {
      const std::string uid = t["id"];
      try {
        if (sync_.ever_had(uid)) {  // it came before, and may have been changed or deleted since then
          status["status"] = "ok";
          if (const int64_t id = store_.id_of(uid)) {
            status["id"] = id;
            status["title"] = store_.get(id).value_or(Note{}).title;
          }
        } else {
          status = brain_.capture({{"text", t["text"]}}, uid);
          status["status"] = "ok";
        }
      } catch (const ServiceError& e) {
        if (e.status != 400) throw;
      }
    }
    out["thoughts"].push_back(status);
  }
  return out;
}
