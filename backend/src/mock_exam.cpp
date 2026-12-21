#include "mock_exam.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>

#include "service.hpp"
#include "unicode_tables.hpp"

using json = nlohmann::json;

namespace mock_exam {
namespace {

// 0 = certainly known, 1 = certainly forgotten. New cards count as fairly weak.
double weakness(const Card& c, int64_t now) {
  if (c.sched.state == fsrs::State::New) return 0.8;
  return 1 - std::clamp(fsrs::retrievability(c.sched, now), 0.0, 1.0);
}

// Never zero: what is known well is asked now and then, too.
double weight(const Card& c, int64_t now) { return 0.2 + weakness(c, now); }

// Weighted random order (Efraimidis–Spirakis): a higher weight comes first more often.
double lot(double w, std::mt19937& rng) {
  double u = std::uniform_real_distribution<double>(1e-9, 1.0)(rng);
  return std::log(u) / w;
}

std::string str(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : "";
}

json array(const json& j, const char* key) { return j.is_object() && j.contains(key) && j[key].is_array() ? j[key] : json::array(); }

void lower(std::string& s) {
  for (size_t i = 0; i < s.size(); ++i) {
    auto c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      s[i] = static_cast<char>(std::tolower(c));
    } else if ((c >> 5) == 0x6 && i + 1 < s.size()) {  // two bytes: ä, é, Cyrillic, Greek
      char32_t cp = char32_t(c & 0x1F) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
      for (const auto& [up, low] : unicode_tables::kLower)
        if (up == cp && low >= 0x80 && low < 0x800) {
          s[i] = static_cast<char>(0xC0 | low >> 6);
          s[i + 1] = static_cast<char>(0x80 | (low & 0x3F));
          break;
        }
      ++i;
    }
  }
}

// Case, spacing, a final full stop, a leading article, "3,14" for "3.14" and link brackets make no
// difference; signs inside do ("-5", "a+b").
std::string normal(std::string s) {
  for (size_t open; (open = s.find("[[")) != std::string::npos;) {
    size_t close = s.find("]]", open);
    if (close == std::string::npos) break;
    std::string link = s.substr(open + 2, close - open - 2);
    if (size_t bar = link.find('|'); bar != std::string::npos) link = link.substr(bar + 1);
    s = s.substr(0, open) + link + s.substr(close + 2);
  }
  lower(s);
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '$') continue;
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      if (!out.empty() && out.back() != ' ') out += ' ';
    } else if (c == ',' && i > 0 && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i - 1])) &&
               std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
      out += '.';
    } else {
      out += c;
    }
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  for (const char* a : {"der ", "die ", "das ", "ein ", "eine ", "the ", "a ", "an "})
    if (const std::string art = a; out.size() > art.size() && out.compare(0, art.size(), art) == 0) return out.substr(art.size());
  return out;
}

std::optional<int> check_parts(const std::vector<std::string>& wanted, const json& answer) {
  if (!answer.is_array() || wanted.empty()) return std::nullopt;
  size_t hits = 0, filled = 0;
  for (size_t i = 0; i < wanted.size(); ++i) {
    const std::string given = i < answer.size() && answer[i].is_string() ? normal(answer[i].get<std::string>()) : "";
    if (given.empty()) continue;
    ++filled;
    hits += given == normal(wanted[i]);
  }
  if (!filled) return std::nullopt;  // maybe answered on paper
  return hits == wanted.size() ? Right : hits ? Partly : Wrong;
}

std::optional<int> check_list(const json& items, const std::string& answer) {
  std::set<std::string> open;
  for (const auto& i : items)
    if (i.is_string()) open.insert(normal(i.get<std::string>()));
  const size_t total = open.size();
  std::istringstream in(answer);
  size_t hits = 0;
  for (std::string line; std::getline(in, line);) {
    if (open.erase(normal(line))) {
      ++hits;
      continue;
    }
    // "- item", "2. item"
    size_t p = line.find_first_not_of(" \t-*•0123456789.)");
    if (p != std::string::npos && p > 0) hits += open.erase(normal(line.substr(p)));
  }
  if (!hits) return std::nullopt;  // perhaps only worded differently
  return hits == total ? Right : Partly;
}

}  // namespace

int question_count(const std::vector<Card>& cards) {
  return static_cast<int>(std::count_if(cards.begin(), cards.end(), [](const Card& c) { return c.kind != "reverse"; }));
}

std::vector<Card> draw(const std::vector<Card>& cards, int count, int64_t now, std::mt19937& rng) {
  std::map<std::pair<int64_t, std::string>, const Card*> reverse;  // by note and term
  for (const auto& c : cards)
    if (c.kind == "reverse") reverse[{c.note_id, str(c.data, "back")}] = &c;

  struct Deck {
    std::vector<std::pair<double, const Card*>> cards;  // in the order they are drawn
    double weight = 0;
    size_t taken = 0;
  };
  std::map<int64_t, Deck> by_note;
  for (const auto& c : cards) {
    if (c.kind == "reverse") continue;
    const Card* pick = &c;
    if (auto r = reverse.find({c.note_id, c.front}); c.kind == "basic" && r != reverse.end())
      if (lot(weight(*r->second, now), rng) > lot(weight(c, now), rng)) pick = r->second;
    Deck& d = by_note[c.note_id];
    d.cards.emplace_back(lot(weight(*pick, now), rng), pick);
    d.weight += weight(*pick, now);
  }

  std::vector<std::pair<double, Deck*>> decks;
  for (auto& [_, d] : by_note) {
    std::sort(d.cards.begin(), d.cards.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    decks.emplace_back(lot(d.weight / double(d.cards.size()), rng), &d);
  }
  std::sort(decks.begin(), decks.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

  std::vector<Card> out;
  // One question per note first, the rest in proportion to how much there is to learn (Sainte-Laguë).
  for (auto& [_, d] : decks)
    if (static_cast<int>(out.size()) < count) out.push_back(*d->cards[d->taken++].second);
  while (static_cast<int>(out.size()) < count) {
    Deck* best = nullptr;
    double most = 0;
    for (auto& [_, d] : decks) {
      const double share = d->taken < d->cards.size() ? d->weight / (2.0 * double(d->taken) + 1) : 0;
      if (share > most) most = share, best = d;
    }
    if (!best) break;
    out.push_back(*best->cards[best->taken++].second);
  }
  std::shuffle(out.begin(), out.end(), rng);
  return out;
}

std::optional<int> check(const std::string& kind, const json& data, const json& answer) {
  if (kind == "cloze") {
    std::vector<std::string> gaps;
    for (const auto& s : array(data, "segments"))
      if (s.is_object() && s.contains("cloze")) gaps.push_back(str(s, "cloze"));
    return check_parts(gaps, answer);
  }
  if (kind == "occlusion") {
    std::vector<std::string> labels;
    for (const auto& m : array(data, "masks")) {
      labels.push_back(str(m, "label"));
      if (labels.back().empty()) return std::nullopt;  // nothing to compare with
    }
    return check_parts(labels, answer);
  }
  if (!answer.is_string()) return std::nullopt;
  const std::string given = answer.get<std::string>();
  if (normal(given).empty()) return std::nullopt;
  if (kind == "list") return check_list(array(data, "items"), given);
  // a different wording can still be right, so only the exact answer is graded
  return normal(given) == normal(str(data, "back")) ? std::optional<int>(Right) : std::nullopt;
}

json without_answer(const std::string& kind, const json& data) {
  if (kind == "cloze") {
    json segments = json::array();
    for (const auto& s : array(data, "segments"))
      segments.push_back(s.is_object() && s.contains("cloze") ? json{{"gap", true}} : json{{"text", str(s, "text")}});
    return {{"segments", segments}};
  }
  if (kind == "list") return {{"count", array(data, "items").size()}};
  if (kind == "occlusion") {
    json masks = json::array();
    for (auto m : array(data, "masks")) {
      if (m.is_object()) m.erase("label");
      masks.push_back(m);
    }
    return {{"src", str(data, "src")}, {"masks", masks}};
  }
  return json::object();
}

}  // namespace mock_exam

// ---- the service: one test from start to result ----------------------------------------

namespace {

constexpr int kMaxQuestions = 200;
constexpr int kMaxMinutes = 600;
constexpr size_t kMaxAnswer = 20'000;
// The last answer is still on its way when the time is up.
constexpr int64_t kGraceMs = 15'000;
// Older results say little about what is known today.
constexpr int64_t kScheduleWithinMs = 86'400'000;

int whole_number(const json& body, const char* key, int fallback, int lo, int hi) {
  if (!body.contains(key)) return fallback;
  if (!body[key].is_number_integer()) throw ServiceError(400, std::string(key) + " must be a whole number");
  const auto v = body[key].get<int64_t>();
  if (v < lo || v > hi) throw ServiceError(400, std::string(key) + " must be between " + std::to_string(lo) + " and " + std::to_string(hi));
  return static_cast<int>(v);
}

bool can_schedule(const MockTest& t) {
  return t.finished_at && t.graded == t.questions && !t.scheduled_at && now_ms() - t.finished_at < kScheduleWithinMs;
}

json summary(const MockTest& t) {
  return {{"id", t.id},
          {"exam_id", t.exam_id},
          {"started_at", t.started_at},
          {"ends_at", t.ends_at ? json(t.ends_at) : json(nullptr)},
          {"finished_at", t.finished_at ? json(t.finished_at) : json(nullptr)},
          {"scheduled", t.scheduled_at > 0},
          {"can_schedule", can_schedule(t)},
          {"questions", t.questions},
          {"graded", t.graded},
          {"score", t.finished_at && t.graded == t.questions && t.questions ? json(t.points / (2.0 * t.questions)) : json(nullptr)}};
}

}  // namespace

// Loads a test; one whose time ran out while nobody was looking is closed first.
MockTest Service::mock_test_now(int64_t id) {
  auto t = store_.mock_test(id);
  if (t && !t->finished_at && t->ends_at && now_ms() > t->ends_at + kGraceMs) {
    store_.finish_mock_test(id, t->ends_at, mock_exam::check);
    t = store_.mock_test(id);
  }
  if (!t) throw ServiceError(404, "test not found");
  return *t;
}

json Service::mock_test_json(int64_t id) {
  const MockTest t = mock_test_now(id);
  json out = summary(t);
  // the browser's clock may be wrong, so it gets the time that is left
  out["remaining_ms"] = t.ends_at && !t.finished_at ? json(std::max<int64_t>(0, t.ends_at - now_ms())) : json(nullptr);
  auto exam = store_.exam(t.exam_id);
  out["exam_name"] = exam ? exam->name : "";
  std::map<int64_t, bool> exists;
  json items = json::array();
  for (const auto& q : store_.mock_questions(id)) {
    json j = {{"position", q.position}, {"kind", q.kind}, {"front", q.front}, {"answer", q.answer}};
    if (!t.finished_at) {
      j["data"] = mock_exam::without_answer(q.kind, q.data);
    } else {
      if (!exists.count(q.note_id)) {
        auto n = store_.get(q.note_id);
        exists[q.note_id] = n && n->created_at <= t.started_at;  // ids of deleted notes can be given out again
      }
      j["data"] = q.data;
      j["note_id"] = q.note_id;
      j["note_title"] = q.note_title;
      j["note_exists"] = exists[q.note_id];
      j["grade"] = q.grade ? json(*q.grade) : json(nullptr);
      j["automatic"] = q.automatic;
    }
    items.push_back(j);
  }
  out["items"] = items;
  return out;
}

json Service::list_mock_tests(int64_t exam_id) {
  if (!store_.exam(exam_id)) throw ServiceError(404, "exam not found");
  json tests = json::array();
  for (const auto& t : store_.mock_tests(exam_id)) tests.push_back(summary(t.finished_at ? t : mock_test_now(t.id)));
  return {{"available", std::min(kMaxQuestions, mock_exam::question_count(store_.cards_in({exam_id, ""})))}, {"tests", tests}};
}

json Service::start_mock_test(int64_t exam_id, const json& body) {
  if (!store_.exam(exam_id)) throw ServiceError(404, "exam not found");
  const int questions = whole_number(body, "questions", 20, 1, kMaxQuestions);
  const int minutes = whole_number(body, "minutes", questions, 0, kMaxMinutes);  // 0 = no limit
  for (const auto& t : store_.mock_tests(exam_id))
    if (!t.finished_at) mock_test_now(t.id);  // closes it if its time is over
  static thread_local std::mt19937 rng{std::random_device{}()};
  const int64_t now = now_ms();
  const auto cards = mock_exam::draw(store_.cards_in({exam_id, ""}), questions, now, rng);
  if (cards.empty()) throw ServiceError(409, "the notes of this exam have no cards");
  auto id = store_.create_mock_test(exam_id, now, minutes ? now + minutes * int64_t{60'000} : 0, cards);
  if (!id) throw ServiceError(409, "a test for this exam is already running");
  return mock_test_json(*id);
}

void Service::save_mock_answer(int64_t id, const json& body) {
  if (mock_test_now(id).finished_at) throw ServiceError(409, "the test is over");
  const int position = whole_number(body, "position", -1, 0, kMaxQuestions);
  const json answer = body.value("answer", json(""));
  bool ok = answer.is_string() || answer.is_array();
  if (answer.is_array())
    for (const auto& a : answer) ok = ok && a.is_string();
  if (!ok) throw ServiceError(400, "answer must be a text or a list of texts");
  const std::string text = answer.dump(-1, ' ', false, json::error_handler_t::replace);
  if (text.size() > kMaxAnswer) throw ServiceError(400, "answer too long");
  if (!store_.save_mock_answer(id, position, text)) throw ServiceError(404, "question not found");
}

json Service::finish_mock_test(int64_t id) {
  const MockTest t = mock_test_now(id);
  const int64_t now = now_ms();
  if (!t.finished_at) store_.finish_mock_test(id, t.ends_at ? std::min(now, t.ends_at) : now, mock_exam::check);
  return mock_test_json(id);
}

json Service::grade_mock_test(int64_t id, const json& body) {
  if (!mock_test_now(id).finished_at) throw ServiceError(409, "the test is still running");
  if (!body.contains("grades") || !body["grades"].is_array() || body["grades"].size() > kMaxQuestions)
    throw ServiceError(400, "grades must be a list");
  std::vector<std::pair<int, int>> grades;
  for (const auto& g : body["grades"]) {
    if (!g.is_object() || !g.contains("position") || !g.contains("grade")) throw ServiceError(400, "each entry needs position and grade");
    grades.emplace_back(whole_number(g, "position", 0, 0, kMaxQuestions), whole_number(g, "grade", 0, mock_exam::Wrong, mock_exam::Right));
  }
  store_.grade_mock_test(id, grades);
  return summary(mock_test_now(id));
}

// Right = "Good", partly = "Hard", wrong = "Again". Skipped are cards that were changed or deleted
// since the test and those studied after it: the newer review knows better.
json Service::schedule_mock_test(int64_t id) {
  const MockTest t = mock_test_now(id);
  if (!t.finished_at || t.graded < t.questions) throw ServiceError(409, "grade all questions first");
  if (now_ms() - t.finished_at >= kScheduleWithinMs) throw ServiceError(409, "this test is too old for that");
  if (!store_.claim_mock_schedule(id, now_ms())) throw ServiceError(409, "these results were already used");
  int updated = 0, skipped = 0;
  for (const auto& q : store_.mock_questions(id)) {
    auto c = store_.card(q.card_id);
    if (!c || c->note_id != q.note_id || c->kind != q.kind || c->front != q.front || c->sched.last_review >= t.finished_at) {
      ++skipped;
      continue;
    }
    const auto rating = *q.grade == mock_exam::Right ? fsrs::Good : *q.grade == mock_exam::Partly ? fsrs::Hard : fsrs::Again;
    store_.review_card(q.card_id, rating, now_ms(), fsrs_params());
    ++updated;
  }
  return {{"updated", updated}, {"skipped", skipped}};
}

void Service::delete_mock_test(int64_t id) {
  if (!store_.delete_mock_test(id)) throw ServiceError(404, "test not found");
}
