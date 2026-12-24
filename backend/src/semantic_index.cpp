#include "semantic_index.hpp"

#include "note_model.hpp"

#include <hnswlib/hnswlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <utility>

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
constexpr float kCrowdShare = 0.5f;  // more finds more in a mixed vault, but too little in one about a single subject

float dot(const std::vector<float>& a, const std::vector<float>& b) {
  float s = 0;
  for (size_t i = 0; i < a.size(); ++i) s += a[i] * b[i];
  return s;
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

int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

SemanticIndex::SemanticIndex(NoteStore& store, std::unique_ptr<Embedder> embedder) : store_(store) {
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
  std::vector<float> background;
  SimilarNotes::Space space_of;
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
      if (e->remove_language()) space_of.language = main_direction(std::move(texts), background);
      if (auto known = note_model(e->name(), dim)) {
        space_of.in = std::move(known->in), space_of.out = std::move(known->out);
        space_of.crowd_share = kCrowdShare;
      }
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
  std::lock_guard changing(notes_mu_);
  std::lock_guard lock(index_mu_);
  // the old index is destroyed when these locals go out of scope (hnsw before its space)
  std::swap(space, space_);
  std::swap(hnsw, hnsw_);
  vectors_.swap(vectors);
  background_.swap(background);
  std::swap(space_of, space_of_);
  notes_.reset();
  capacity_ = capacity;
  dim_ = dim;
}

float SemanticIndex::note_threshold(const Embedder& e) {
  if (e.centred_threshold() <= 0) return e.link_threshold();
  return note_model_threshold(e.name(), e.dim()).value_or(e.centred_threshold());
}

void SemanticIndex::unlike_changed(bool relink) {
  const auto pairs = store_.unlike_pairs();
  {
    std::lock_guard changing(notes_mu_);
    if (notes_) {
      auto next = std::make_shared<SimilarNotes>(*notes_);  // the worker may be reading this one
      next->set_unlike(pairs);
      std::lock_guard lock(index_mu_);
      notes_ = std::move(next);
    }
  }
  if (!relink) return;
  {
    std::lock_guard lock(queue_mu_);
    relink_ = true;
  }
  queue_cv_.notify_all();
}

void SemanticIndex::set_passages(int64_t id, const std::string& model, std::vector<std::vector<int8_t>> passages) {
  const auto e = current();
  if (!e || e->name() != model) return;
  {
    std::lock_guard lock(index_mu_);
    if (passages_model_ != model) passages_.clear(), passages_model_ = model;
    if (passages.size() < 2 && !passages_.count(id)) return;
    if (passages.size() < 2) passages_.erase(id);
    else passages_[id] = std::move(passages);
  }
  std::lock_guard lock(queue_mu_);
  refresh_.insert(id);
}

void SemanticIndex::passages_done() {
  {
    std::lock_guard lock(queue_mu_);
    if (refresh_.empty()) return;
    passages_done_ = true;
  }
  queue_cv_.notify_all();
}

std::pair<size_t, size_t> SemanticIndex::closest(const std::vector<std::vector<int8_t>>& a, const std::vector<std::vector<int8_t>>& b) {
  SimilarNotes::Space space;
  {
    std::lock_guard lock(index_mu_);
    space = space_of_;
    space.centre = centre();
  }
  return SimilarNotes::closest(space, a, b);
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
  passages_.erase(id);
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
    if (passages_done_ && queue_.empty()) {
      passages_done_ = false;
      const auto ids = std::exchange(refresh_, {});
      lock.unlock();
      const bool all = indexed() <= kAlwaysRelink || ids.size() > 50;
      try {
        if (const auto e = current(); e && !all) refresh(e, ids, true);
      } catch (const std::exception& e) {
        std::cerr << "linking similar notes failed: " << e.what() << "\n";
      }
      lock.lock();
      if (all) relink_ = true;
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
  bool last;
  {
    std::lock_guard lock(queue_mu_);
    last = queue_.empty();
  }
  refresh(e, {id}, last);
}

// Brings these notes and their links up to date, leaving the rest as it is.
void SemanticIndex::refresh(const std::shared_ptr<Embedder>& e, const std::set<int64_t>& ids, bool with_links) {
  if (!notes()) return;  // makes it if necessary
  const auto links = with_links ? store_.link_pairs() : SimilarNotes::Pairs{};
  std::vector<std::pair<int64_t, Scored>> found;
  {
    std::lock_guard changing(notes_mu_);
    std::lock_guard lock(index_mu_);
    if (!notes_) return;  // the model was switched
    for (int64_t id : ids) {
      const auto v = vectors_.find(id);
      if (v == vectors_.end()) continue;
      notes_->put(id, v->second);
      if (const auto p = passages_.find(id); p != passages_.end() && !background_.empty() && passages_model_ == e->name()) notes_->set_passages(id, p->second);
    }
    if (with_links) notes_->set_links(links);
    for (int64_t id : ids) found.emplace_back(id, similar_here(*notes_, id, kLinksPerNote));
  }
  if (e != current()) return;
  for (const auto& [id, best] : found) store_.set_semantic_links(id, best);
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

// What the notes are compared with. `fresh`: made anew from the present notes.
std::shared_ptr<const SimilarNotes> SemanticIndex::notes(bool fresh) {
  const auto e = current();
  if (!e) return nullptr;
  std::lock_guard changing(notes_mu_);
  if (notes_ && !fresh) return notes_;
  const auto links = store_.link_pairs(), unlike = store_.unlike_pairs();
  std::unordered_map<int64_t, std::vector<float>> vectors;
  decltype(passages_) passages;
  SimilarNotes::Space space;
  {
    std::lock_guard lock(index_mu_);
    vectors = vectors_;
    // a model without a centre is used as it always was
    if (!background_.empty() && passages_model_ == e->name()) passages = passages_;
    space = space_of_;
    space.centre = centre();
  }
  auto next = std::make_shared<SimilarNotes>(vectors, std::move(space), note_threshold(*e));
  for (const auto& [id, p] : passages) next->set_passages(id, p);
  next->set_links(links);
  next->set_unlike(unlike);
  std::lock_guard lock(index_mu_);
  return notes_ = std::move(next);
}

void SemanticIndex::relink_all() {
  const auto e = current();
  const auto now = notes(true);
  if (!e || !now) return;
  std::vector<NoteStore::SemanticLink> links;
  std::vector<float> crowds;
  const bool done = now->all(
      kLinksPerNote,
      [&](int64_t id, const Scored& best) {
        for (const auto& [other, score] : best) links.push_back({id, other, score});
      },
      [&] {
        std::lock_guard lock(queue_mu_);
        return !stop_ && !relink_;  // shutting down, or already outdated
      },
      &crowds);
  if (!done || e != current()) return;
  {
    std::lock_guard changing(notes_mu_);
    std::lock_guard lock(index_mu_);
    if (notes_ && notes_->size() == crowds.size()) notes_->set_crowds(std::move(crowds));
  }
  store_.replace_semantic_links(links);
  linked_notes_ = now->size();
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
  const auto now = notes();
  if (!now) return {};
  // The worker changes a large vault's notes one by one.
  std::lock_guard lock(index_mu_);
  return similar_here(*now, id, k);
}

SemanticIndex::Scored SemanticIndex::similar_here(const SimilarNotes& notes, int64_t id, size_t k) const {
  Scored out = notes.similar(id, k + 4);
  std::erase_if(out, [&](const auto& s) { return !vectors_.count(s.first); });  // deleted since
  if (out.size() > k) out.resize(k);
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
