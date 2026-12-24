#include "similar_notes.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace {

constexpr size_t kCandidates = 20;  // notes compared by passages; more change nothing (scripts/model-eval)
constexpr size_t kCrowdFrom = 8, kCrowdTo = 16;  // of the nearest notes, see the header; at most kCandidates
constexpr size_t kMaxPassages = 24;
constexpr size_t kManyLinks = 8;    // an index page links to everything, that says nothing about its topic
constexpr float kLinkShare = 0.2f, kUnlikeShare = 0.2f;

// Written so that the compiler can use vector instructions without -ffast-math.
float dot(const float* a, const float* b, size_t n) {
  float s[8] = {};
  size_t i = 0;
  for (; i + 8 <= n; i += 8)
    for (size_t k = 0; k < 8; ++k) s[k] += a[i + k] * b[i + k];
  float sum = 0;
  for (; i < n; ++i) sum += a[i] * b[i];
  for (float x : s) sum += x;
  return sum;
}

int32_t dot(const int8_t* a, const int8_t* b, size_t n) {
  int32_t s = 0;
  for (size_t i = 0; i < n; ++i) s += int32_t(a[i]) * b[i];
  return s;
}

void keep(std::vector<std::pair<float, uint32_t>>& best, float score, uint32_t note, size_t k) {
  const auto worse = std::greater<std::pair<float, uint32_t>>();  // the worst one is in front
  if (best.size() == k) {
    if (score <= best.front().first) return;
    std::pop_heap(best.begin(), best.end(), worse);
    best.back() = {score, note};
  } else {
    best.emplace_back(score, note);
  }
  std::push_heap(best.begin(), best.end(), worse);
}

std::vector<float> to_floats(const std::vector<int8_t>& v) {
  std::vector<float> out(v.begin(), v.end());
  const float norm = std::sqrt(dot(out.data(), out.data(), out.size()));
  if (norm > 0)
    for (auto& x : out) x /= norm;
  return out;
}

}  // namespace

std::vector<float> SimilarNotes::Space::place(std::vector<float> v) const {
  const size_t n = v.size();
  auto normalize = [&] {
    const float norm = std::sqrt(dot(v.data(), v.data(), n));
    if (norm > 0)
      for (auto& x : v) x /= norm;
  };
  if (centre.size() != n) return v;
  for (size_t i = 0; i < n; ++i) v[i] -= centre[i];
  if (language.size() == n) {
    const float along = dot(v.data(), language.data(), n);
    for (size_t i = 0; i < n; ++i) v[i] -= along * language[i];
  }
  normalize();
  if (in.empty() || in.size() % n || out.size() != in.size()) return v;
  std::vector<float> along(in.size() / n);
  for (size_t r = 0; r < along.size(); ++r) along[r] = dot(v.data(), in.data() + r * n, n);
  for (size_t r = 0; r < along.size(); ++r)
    for (size_t i = 0; i < n; ++i) v[i] += along[r] * out[r * n + i];
  normalize();
  return v;
}

SimilarNotes::SimilarNotes(const std::unordered_map<Id, std::vector<float>>& notes, Space space, float threshold)
    : space_(std::move(space)), threshold_(threshold) {
  dim_ = space_.centre.empty() && !notes.empty() ? notes.begin()->second.size() : space_.centre.size();
  for (const auto& [id, v] : notes)
    if (v.size() == dim_ && dim_) ids_.push_back(id);
  std::sort(ids_.begin(), ids_.end());  // the same result every time
  whole_.reserve(ids_.size() * dim_);
  for (Id id : std::exchange(ids_, {})) put(id, notes.at(id));
}

void SimilarNotes::add(Passages& p, const std::vector<float>& v) const {
  float top = 0;
  for (float x : v) top = std::max(top, std::abs(x));
  const size_t at = p.v.size();
  for (float x : v) p.v.push_back(static_cast<int8_t>(top > 0 ? std::lround(x / top * 127) : 0));
  const float norm = std::sqrt(static_cast<float>(dot(p.v.data() + at, p.v.data() + at, dim_)));
  p.scale.push_back(norm > 0 ? 1 / norm : 0);
  ++p.count;
}

void SimilarNotes::put(Id note, const std::vector<float>& vector) {
  if (!dim_) dim_ = vector.size();
  if (vector.size() != dim_) return;
  const auto v = space_.place(vector);
  const auto [it, added] = index_.try_emplace(note, static_cast<uint32_t>(ids_.size()));
  if (added) {
    ids_.push_back(note);
    whole_.insert(whole_.end(), v.begin(), v.end());
    passages_.emplace_back(), links_.emplace_back(), unlike_.emplace_back();
    return;
  }
  std::copy(v.begin(), v.end(), whole_.begin() + static_cast<std::ptrdiff_t>(it->second * dim_));
  passages_[it->second] = {};
  if (it->second < crowds_.size()) crowds_[it->second] = -1;
}

void SimilarNotes::set_passages(Id note, const std::vector<std::vector<int8_t>>& passages) {
  const auto it = index_.find(note);
  if (it == index_.end()) return;
  Passages& p = passages_[it->second] = {};
  if (passages.size() < 2) return;
  for (size_t i = 0; i < std::min(passages.size(), kMaxPassages); ++i)
    if (passages[i].size() == dim_) add(p, space_.place(to_floats(passages[i])));
}

std::vector<std::vector<uint32_t>> SimilarNotes::neighbours(const Pairs& pairs) const {
  std::vector<std::vector<uint32_t>> out(ids_.size());
  for (const auto& [a, b] : pairs) {
    const auto x = index_.find(a), y = index_.find(b);
    if (x == index_.end() || y == index_.end() || a == b) continue;
    out[x->second].push_back(y->second);
    out[y->second].push_back(x->second);
  }
  for (auto& v : out) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
  }
  return out;
}

void SimilarNotes::set_links(const Pairs& links) {
  links_ = neighbours(links);
  for (auto& v : links_)
    if (v.size() > kManyLinks) v.clear();
}

void SimilarNotes::set_unlike(const Pairs& pairs) { unlike_ = neighbours(pairs); }

// Every passage of one note with the closest one of the other, averaged over both notes.
float SimilarNotes::between(size_t a, size_t b) const {
  const Passages *p = &passages_[a], *q = &passages_[b];
  if (!p->count && !q->count) return dot(row(a), row(b), dim_);
  Passages one;
  if (!p->count) add(one, {row(a), row(a) + dim_}), p = &one;
  if (!q->count) add(one, {row(b), row(b) + dim_}), q = &one;
  std::vector<float> best(q->count, -1.f);
  float sum = 0;
  for (size_t i = 0; i < p->count; ++i) {
    float top = -1;
    for (size_t j = 0; j < q->count; ++j) {
      const float s = p->scale[i] * q->scale[j] * static_cast<float>(dot(p->v.data() + i * dim_, q->v.data() + j * dim_, dim_));
      top = std::max(top, s);
      best[j] = std::max(best[j], s);
    }
    sum += top;
  }
  float back = 0;
  for (float s : best) back += s;
  return (sum / static_cast<float>(p->count) + back / static_cast<float>(q->count)) / 2;
}

SimilarNotes::Near SimilarNotes::nearest(size_t i) const {
  Near best;
  for (size_t j = 0; j < size(); ++j)
    if (j != i) keep(best, dot(row(i), row(j), dim_), static_cast<uint32_t>(j), kCandidates);
  return best;
}

float SimilarNotes::crowd(const Near& near) {
  std::vector<float> s;
  for (const auto& [score, _] : near) s.push_back(score);
  std::sort(s.begin(), s.end(), std::greater<>());
  float sum = 0;  // notes that are missing count as not similar at all
  for (size_t i = kCrowdFrom; i < std::min(s.size(), kCrowdTo); ++i) sum += s[i];
  return std::max(0.f, sum / static_cast<float>(kCrowdTo - kCrowdFrom));
}

SimilarNotes::Scored SimilarNotes::rank(size_t i, size_t k, const std::function<const Near&(size_t)>& near,
                                        const std::function<float(size_t)>& crowd_of) const {
  std::set<uint32_t> candidates;
  for (const auto& [_, j] : near(i)) {
    candidates.insert(j);
    candidates.insert(links_[j].begin(), links_[j].end());
  }
  for (uint32_t l : links_[i])
    for (const auto& [_, j] : near(l)) candidates.insert(j);
  candidates.erase(static_cast<uint32_t>(i));
  for (uint32_t j : unlike_[i]) candidates.erase(j);

  // `score` is how two notes are compared: as a whole to choose the candidates, then by their passages.
  const auto adjusted = [&](size_t j, const auto& score) {
    // How close `b` is to the closest of these notes of `a`; 0 if they are not similar.
    const auto closest_of = [&](const std::vector<uint32_t>& of_a, size_t b) {
      float top = 0;
      for (uint32_t l : of_a)
        if (l != b) top = std::max(top, score(l, b));
      return top >= threshold_ ? top : 0.f;
    };
    return score(i, j) + kLinkShare * std::max(closest_of(links_[i], j), closest_of(links_[j], i)) -
           kUnlikeShare * (closest_of(unlike_[i], j) + closest_of(unlike_[j], i)) / 2;
  };
  Near best;
  const auto crowded = [&](size_t a, size_t b) { return space_.crowd_share > 0 ? space_.crowd_share * (crowd_of(a) + crowd_of(b)) / 2 : 0.f; };
  const auto whole = [&](size_t a, size_t b) { return dot(row(a), row(b), dim_) - crowded(a, b); };
  for (uint32_t j : candidates) keep(best, candidates.size() > kCandidates ? adjusted(j, whole) : 0.f, j, kCandidates);
  Scored out;
  for (const auto& [_, j] : best) {
    const float s = adjusted(j, [&](size_t a, size_t b) { return between(a, b) - crowded(a, b); });
    if (s >= threshold_) out.emplace_back(ids_[j], std::min(s, 1.f));
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
  if (out.size() > k) out.resize(k);
  return out;
}

SimilarNotes::Scored SimilarNotes::similar(Id note, size_t k) const {
  const auto it = index_.find(note);
  if (it == index_.end()) return {};
  std::map<size_t, Near> known;
  const auto near = [&](size_t i) -> const Near& {
    const auto [n, added] = known.try_emplace(i);
    if (added) n->second = nearest(i);
    return n->second;
  };
  return rank(it->second, k, near, [&](size_t i) { return i < crowds_.size() && crowds_[i] >= 0 ? crowds_[i] : crowd(near(i)); });
}

void SimilarNotes::set_crowds(std::vector<float> crowds) { crowds_ = std::move(crowds); }

bool SimilarNotes::all(size_t k, const std::function<void(Id, const Scored&)>& found, const std::function<bool()>& go_on, std::vector<float>* crowds) const {
  // Each pair once, in blocks that fit into the cache.
  constexpr size_t kBlock = 64;
  std::vector<Near> near(size());
  for (size_t from = 0; from < size(); from += kBlock) {
    if (!go_on()) return false;
    const size_t to = std::min(size(), from + kBlock);
    for (size_t j = from + 1; j < size(); ++j)
      for (size_t i = from; i < std::min(to, j); ++i) {
        const float s = dot(row(i), row(j), dim_);
        keep(near[i], s, static_cast<uint32_t>(j), kCandidates);
        keep(near[j], s, static_cast<uint32_t>(i), kCandidates);
      }
  }
  std::vector<float> crowd_of;
  for (const auto& n : near) crowd_of.push_back(crowd(n));
  for (size_t i = 0; i < size(); ++i) {
    if (i % 256 == 0 && !go_on()) return false;
    found(ids_[i], rank(i, k, [&](size_t n) -> const Near& { return near[n]; }, [&](size_t n) { return crowd_of[n]; }));
  }
  if (crowds) *crowds = std::move(crowd_of);
  return true;
}

std::pair<size_t, size_t> SimilarNotes::closest(const Space& space, const std::vector<std::vector<int8_t>>& a, const std::vector<std::vector<int8_t>>& b) {
  std::vector<std::vector<float>> y;
  for (const auto& v : b) y.push_back(space.place(to_floats(v)));
  std::pair<size_t, size_t> best{0, 0};
  float top = -2;
  for (size_t i = 0; i < a.size(); ++i) {
    const auto x = space.place(to_floats(a[i]));
    for (size_t j = 0; j < y.size(); ++j)
      if (y[j].size() == x.size())
        if (const float s = dot(x.data(), y[j].data(), x.size()); s > top) top = s, best = {i, j};
  }
  return best;
}
