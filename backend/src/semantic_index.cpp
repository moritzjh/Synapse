#include "semantic_index.hpp"

#include <hnswlib/hnswlib.h>

#include <chrono>
#include <iostream>

namespace {

constexpr int64_t kDebounceMs = 1500;
constexpr size_t kLinksPerNote = 6;
constexpr size_t kInitialCapacity = 1024;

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
  // graph edges of the previous model: recompute them for the notes this model already
  // knows, clear them for the others until they are embedded
  std::vector<std::pair<int64_t, std::vector<float>>> known;
  {
    std::lock_guard lock(index_mu_);
    known.assign(vectors_.begin(), vectors_.end());
  }
  for (const auto& [id, v] : known) {
    Scored links;
    for (const auto& [other, score] : knn(v, kLinksPerNote, id))
      if (score >= e->link_threshold()) links.emplace_back(other, score);
    store_.set_semantic_links(id, links);
  }
  for (int64_t id : stale) store_.set_semantic_links(id, {});
  size_t queued = 0;
  {
    std::lock_guard lock(queue_mu_);
    for (int64_t id : stale) queue_[id] = t;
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
  size_t dim = 0, capacity = 0;
  if (e) {
    dim = e->dim();
    if (dim == 0) {
      std::lock_guard lock(embed_mu_);
      dim = e->embed("init").size();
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
  capacity_ = capacity;
  dim_ = dim;
}

void SemanticIndex::note_changed(int64_t id) {
  if (!enabled()) return;
  {
    std::lock_guard lock(queue_mu_);
    queue_[id] = now_ms() + kDebounceMs;
  }
  queue_cv_.notify_all();
}

void SemanticIndex::note_removed(int64_t id) {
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
    lock.lock();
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
  for (const auto& [other, score] : knn(v, kLinksPerNote, id))
    if (score >= e->link_threshold()) links.emplace_back(other, score);
  store_.set_semantic_links(id, links);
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
  std::vector<float> v;
  {
    std::lock_guard lock(index_mu_);
    auto it = vectors_.find(id);
    if (it == vectors_.end()) return {};
    v = it->second;
  }
  return knn(v, k, id);
}

SemanticIndex::Scored SemanticIndex::search(const std::string& query, size_t k) {
  auto e = current();
  if (!e || query.empty()) return {};
  std::vector<float> v;
  {
    std::lock_guard lock(embed_mu_);
    v = e->embed(query, /*is_query=*/true);
  }
  return knn(v, k, -1);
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
