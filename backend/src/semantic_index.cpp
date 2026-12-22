#include "semantic_index.hpp"

#include <hnswlib/hnswlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

namespace {

constexpr int64_t kDebounceMs = 1500;
constexpr size_t kLinksPerNote = 6;
constexpr size_t kInitialCapacity = 1024;
constexpr size_t kAlwaysRelink = 2000;  // up to this many notes, comparing all pairs takes a fraction of a second

// Unrelated everyday texts. Models of the e5 family give any two texts a similarity of 0.75 or more,
// because all vectors share a large common part. The mean of these texts estimates that part; without
// it a small vault, whose own mean is still dominated by its topics, could not be centred. Half are German,
// half English, so what they differ in most is their language (see main_direction).
constexpr const char* kBackground[] = {
    "A recipe for soup with vegetables.",
    "The train leaves at eight in the morning.",
    "Der Hund spielt im Garten.",
    "Die Hauptstadt von Spanien ist Madrid.",
    "The company published its annual report.",
    "Er hat gestern ein neues Fahrrad gekauft.",
    "Music theory: major and minor chords.",
    "Die Mannschaft gewann das Spiel mit zwei zu eins.",
    "def main(): print(\"hello\")",
    "A contract needs offer and acceptance.",
    "Das Herz pumpt Blut durch den Körper.",
    "The painting was finished in 1889.",
    "Klimawandel und erneuerbare Energien",
    "x^2 + y^2 = r^2",
    "How to install a printer",
    "Philosophy asks what we can know.",
    "Psychologie: Lernen durch Verstärkung",
    "The river flows into the sea.",
    "- buy milk\n- call mom",
    "Grammatik: Nomen, Verben und Adjektive",
    "The planet Mars has two moons.",
    "Steuern werden vom Staat erhoben.",
    "SELECT * FROM table",
    "Chemical bonds: ionic and covalent",
    "Ein Gedicht hat Strophen und Verse.",
    "Meeting on Tuesday about the budget",
    "Die Bibel und der Koran",
    "A plane takes off against the wind.",
    "Marketing: product, price, place, promotion",
    "Der Roman handelt von einer Familie.",
};
constexpr size_t kBackgroundSize = std::size(kBackground);
// The vault's own mean counts at most this much: a vault about a single subject should still
// see its notes as related.
constexpr float kMaxVaultShare = 0.6f;

float dot(const std::vector<float>& a, const std::vector<float>& b) {
  float s = 0;
  for (size_t i = 0; i < a.size(); ++i) s += a[i] * b[i];
  return s;
}

// v without the shared part and without what lies in direction `drop`, normalized again. An empty centre
// leaves v as it is.
std::vector<float> centred(std::vector<float> v, const std::vector<float>& centre, const std::vector<float>& drop) {
  if (centre.size() != v.size()) return v;
  for (size_t i = 0; i < v.size(); ++i) v[i] -= centre[i];
  if (drop.size() == v.size()) {
    const float along = dot(v, drop);
    for (size_t i = 0; i < v.size(); ++i) v[i] -= along * drop[i];
  }
  const float norm = std::sqrt(dot(v, v));
  if (norm > 0)
    for (auto& x : v) x /= norm;
  return v;
}

// Unit vector along which the texts differ most (first principal component, by power iteration).
std::vector<float> main_direction(std::vector<std::vector<float>> texts, const std::vector<float>& mean) {
  for (auto& v : texts)
    for (size_t i = 0; i < v.size(); ++i) v[i] -= mean[i];
  std::vector<float> d = texts.front();
  for (int round = 0; round < 100; ++round) {
    std::vector<float> next(d.size(), 0.f);
    for (const auto& v : texts) {
      const float along = dot(v, d);
      for (size_t i = 0; i < v.size(); ++i) next[i] += along * v[i];
    }
    const float norm = std::sqrt(dot(next, next));
    if (norm <= 0) return {};
    for (auto& x : next) x /= norm;
    d = std::move(next);
  }
  return d;
}

void keep_best(SemanticIndex::Scored& s, size_t k) {
  k = std::min(k, s.size());
  std::partial_sort(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(k), s.end(),
                    [](const auto& a, const auto& b) { return a.second > b.second; });
  s.resize(k);
}

int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

SemanticIndex::SemanticIndex(NoteStore& store, std::unique_ptr<Embedder> embedder) : store_(store) {
  unlike_changed(false);
  thread_ = std::thread([this] { worker(); });
  set_embedder(std::move(embedder));
}

SemanticIndex::~SemanticIndex() {
  {
    std::lock_guard lock(queue_mu_);
    stop_ = true;
  }
  queue_cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void SemanticIndex::set_embedder(std::unique_ptr<Embedder> embedder) {
  std::shared_ptr<Embedder> e(std::move(embedder));
  {
    std::lock_guard lock(queue_mu_);
    queue_.clear();
  }
  // a note being embedded with the old model is dropped in process()
  {
    std::lock_guard lock(model_mu_);
    embedder_ = e;
  }
  build_index(e);
  if (!e) return;
  int64_t t = now_ms();
  std::vector<int64_t> stale = store_.stale_embeddings(e->name());
  // Links of the previous model: gone for notes this model does not know yet, the worker
  // recomputes the others first.
  for (int64_t id : stale) store_.set_semantic_links(id, {});
  size_t queued = 0;
  {
    std::lock_guard lock(queue_mu_);
    for (int64_t id : stale) queue_[id] = t;
    relink_ = true;
    queued = queue_.size();
  }
  queue_cv_.notify_all();
  std::cout << "semantic index: model " << e->name() << ", dim " << dim_ << ", " << indexed() << " notes loaded, "
            << queued << " to embed\n";
}

void SemanticIndex::build_index(const std::shared_ptr<Embedder>& e) {
  std::unique_ptr<hnswlib::InnerProductSpace> space;
  std::unique_ptr<hnswlib::HierarchicalNSW<float>> hnsw;
  std::unordered_map<int64_t, std::vector<float>> vectors;
  std::vector<float> background, language;
  size_t dim = 0, capacity = 0;
  if (e) {
    dim = e->dim();
    if (dim == 0) {
      std::lock_guard lock(embed_mu_);
      dim = e->embed("init").size();
    }
    if (e->centred_threshold() > 0) {
      background.assign(dim, 0.f);
      std::lock_guard lock(embed_mu_);
      std::vector<std::vector<float>> texts;
      for (const char* text : kBackground) {
        texts.push_back(e->embed(text));
        for (size_t i = 0; i < dim; ++i) background[i] += texts.back()[i] / kBackgroundSize;
      }
      if (e->remove_language()) language = main_direction(std::move(texts), background);
    }
    auto stored = store_.load_embeddings(e->name());
    capacity = std::max(kInitialCapacity, stored.size() * 2);
    space = std::make_unique<hnswlib::InnerProductSpace>(dim);
    hnsw = std::make_unique<hnswlib::HierarchicalNSW<float>>(space.get(), capacity, 16, 200);
    hnsw->setEf(64);
    for (auto& [id, v] : stored) {
      if (v.size() != dim) continue;
      hnsw->addPoint(v.data(), static_cast<hnswlib::labeltype>(id));
      vectors[id] = std::move(v);
    }
  }
  std::lock_guard lock(index_mu_);
  // the old index is destroyed when these locals go out of scope (hnsw before its space)
  std::swap(space, space_);
  std::swap(hnsw, hnsw_);
  vectors_.swap(vectors);
  background_.swap(background);
  language_.swap(language);
  capacity_ = capacity;
  dim_ = dim;
}

void SemanticIndex::unlike_changed(bool relink) {
  std::set<std::pair<int64_t, int64_t>> pairs;
  for (const auto& [a, b] : store_.unlike_pairs()) pairs.emplace(std::min(a, b), std::max(a, b));
  {
    std::lock_guard lock(index_mu_);
    unlike_.swap(pairs);
  }
  if (!relink) return;
  {
    std::lock_guard lock(queue_mu_);
    relink_ = true;
  }
  queue_cv_.notify_all();
}

void SemanticIndex::note_changed(int64_t id) {
  if (on_changed_) on_changed_(id);
  if (!enabled()) return;
  {
    std::lock_guard lock(queue_mu_);
    queue_[id] = now_ms() + kDebounceMs;
  }
  queue_cv_.notify_all();
}

void SemanticIndex::note_removed(int64_t id) {
  if (on_removed_) on_removed_(id);
  {
    std::lock_guard lock(queue_mu_);
    queue_.erase(id);
  }
  std::lock_guard lock(index_mu_);
  if (hnsw_ && vectors_.erase(id)) hnsw_->markDelete(static_cast<hnswlib::labeltype>(id));
}

void SemanticIndex::worker() {
  std::unique_lock lock(queue_mu_);
  while (!stop_) {
    if (relink_) {
      relink_ = false;
      lock.unlock();
      try {
        relink_all();
      } catch (const std::exception& e) {
        std::cerr << "linking similar notes failed: " << e.what() << "\n";
      }
      lock.lock();
      continue;
    }
    if (queue_.empty()) {
      queue_cv_.wait(lock);
      continue;
    }
    auto next = std::min_element(queue_.begin(), queue_.end(),
                                 [](const auto& a, const auto& b) { return a.second < b.second; });
    int64_t wait = next->second - now_ms();
    if (wait > 0) {
      queue_cv_.wait_for(lock, std::chrono::milliseconds(wait));
      continue;
    }
    int64_t id = next->first;
    queue_.erase(next);
    lock.unlock();
    try {
      process(id);
    } catch (const std::exception& e) {
      std::cerr << "embedding note " << id << " failed: " << e.what() << "\n";
    }
    const size_t n = indexed();
    lock.lock();
    // Every new note shifts the vault's mean a little, so once the queue is empty all links are
    // brought up to date – in a large vault only after it has grown noticeably.
    if (queue_.empty() && (n <= kAlwaysRelink || n > linked_notes_ + linked_notes_ / 10)) relink_ = true;
  }
}

void SemanticIndex::process(int64_t id) {
  auto job = store_.embed_job(id);
  if (!job) return note_removed(id);

  auto e = current();
  if (!e) return;
  std::vector<float> v;
  {
    std::lock_guard lock(embed_mu_);
    v = e->embed(job->text);
  }
  if (e != current()) return;  // the model was switched meanwhile
  // The note changed while we were embedding; the newer version is queued.
  if (!store_.save_embedding(id, e->name(), job->version, v)) return;

  index_put(id, v);
  Scored links;
  for (const auto& [other, score] : similar(id, kLinksPerNote))
    if (score >= note_threshold(*e)) links.emplace_back(other, score);
  store_.set_semantic_links(id, links);
}

std::vector<float> SemanticIndex::centre() const {
  if (background_.empty()) return {};
  const size_t n = vectors_.size();
  const float share = std::min(kMaxVaultShare, float(n) / float(n + kBackgroundSize));
  std::vector<float> c(background_.size(), 0.f);
  for (const auto& [_, v] : vectors_)
    for (size_t i = 0; i < c.size(); ++i) c[i] += v[i];
  for (size_t i = 0; i < c.size(); ++i) c[i] = (n ? share * c[i] / float(n) : 0.f) + (1 - share) * background_[i];
  return c;
}

void SemanticIndex::relink_all() {
  auto e = current();
  if (!e) return;
  std::vector<std::pair<int64_t, std::vector<float>>> notes;
  std::set<std::pair<int64_t, int64_t>> apart;
  {
    std::lock_guard lock(index_mu_);
    const auto c = centre();
    notes.reserve(vectors_.size());
    for (const auto& [id, v] : vectors_) notes.emplace_back(id, centred(v, c, language_));
    apart = unlike_;
  }
  const float threshold = note_threshold(*e);
  std::vector<NoteStore::SemanticLink> links;
  for (size_t i = 0; i < notes.size(); ++i) {
    {
      std::lock_guard lock(queue_mu_);
      if (stop_ || relink_) return;  // shutting down, or already outdated
    }
    Scored best;
    for (size_t j = 0; j < notes.size(); ++j) {
      if (j == i) continue;
      const float s = dot(notes[i].second, notes[j].second);
      if (s >= threshold && !apart.count(std::minmax(notes[i].first, notes[j].first))) best.emplace_back(notes[j].first, s);
    }
    keep_best(best, kLinksPerNote);
    for (const auto& [other, score] : best) links.push_back({notes[i].first, other, score});
  }
  if (e != current()) return;
  store_.replace_semantic_links(links);
  linked_notes_ = notes.size();
}

void SemanticIndex::index_put(int64_t id, const std::vector<float>& v) {
  std::lock_guard lock(index_mu_);
  if (!hnsw_ || v.size() != dim_) return;
  if (!vectors_.count(id) && hnsw_->getCurrentElementCount() >= capacity_) {
    capacity_ *= 2;
    hnsw_->resizeIndex(capacity_);
  }
  // addPoint on an existing (or deleted) label updates it in place.
  hnsw_->addPoint(v.data(), static_cast<hnswlib::labeltype>(id));
  vectors_[id] = v;
}

SemanticIndex::Scored SemanticIndex::knn(const std::vector<float>& v, size_t k, int64_t exclude) {
  std::lock_guard lock(index_mu_);
  size_t n = vectors_.size();
  if (n == 0 || !hnsw_ || v.size() != dim_) return {};
  auto pq = hnsw_->searchKnn(v.data(), std::min(n, k + 1));
  Scored out;
  while (!pq.empty()) {
    auto [dist, label] = pq.top();
    pq.pop();
    if (static_cast<int64_t>(label) != exclude) out.emplace_back(static_cast<int64_t>(label), 1.f - dist);
  }
  std::reverse(out.begin(), out.end());  // best first
  if (out.size() > k) out.resize(k);
  return out;
}

SemanticIndex::Scored SemanticIndex::similar(int64_t id, size_t k) {
  // Compares with every note: the HNSW index is ordered by the uncentred vectors and would
  // return other neighbours. A few milliseconds for thousands of notes.
  std::lock_guard lock(index_mu_);
  auto it = vectors_.find(id);
  if (it == vectors_.end()) return {};
  const auto c = centre();
  const auto v = centred(it->second, c, language_);
  Scored out;
  out.reserve(vectors_.size());
  for (const auto& [other, u] : vectors_)
    if (other != id && u.size() == v.size() && !unlike(id, other)) out.emplace_back(other, dot(v, centred(u, c, language_)));
  keep_best(out, k);
  return out;
}

std::vector<float> SemanticIndex::embed_query(const std::string& query) {
  auto e = current();
  if (!e || query.empty()) return {};
  std::lock_guard lock(embed_mu_);
  return e->embed(query, /*is_query=*/true);
}

SemanticIndex::Scored SemanticIndex::search(const std::string& query, size_t k) {
  const auto v = embed_query(query);
  return v.empty() ? Scored{} : knn(v, k, -1);
}

std::vector<std::vector<float>> SemanticIndex::embed_all(const std::vector<std::string>& texts) {
  std::vector<std::vector<float>> out;
  auto e = current();
  if (!e) return out;
  out.reserve(texts.size());
  for (const auto& t : texts) {
    // one text per lock, so the indexing worker and searches are not starved
    std::lock_guard lock(embed_mu_);
    out.push_back(e->embed(t));
  }
  return out;
}

size_t SemanticIndex::indexed() {
  std::lock_guard lock(index_mu_);
  return vectors_.size();
}

size_t SemanticIndex::pending() {
  std::lock_guard lock(queue_mu_);
  return queue_.size();
}
