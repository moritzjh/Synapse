#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "embedder.hpp"
#include "note_store.hpp"
#include "similar_notes.hpp"

namespace hnswlib {
template <typename T>
class HierarchicalNSW;
class InnerProductSpace;
}  // namespace hnswlib

// Keeps an HNSW vector index of all notes in sync with the database and
// derives "semantic" graph edges between notes with similar content.
// Embedding runs on a background thread, debounced so that autosave while
// typing does not re-embed on every keystroke.
class SemanticIndex {
 public:
  using Scored = std::vector<std::pair<int64_t, float>>;

  // `embedder` may be null: the index is then disabled and all queries are empty.
  SemanticIndex(NoteStore& store, std::unique_ptr<Embedder> embedder);
  ~SemanticIndex();

  // Switches to another model (null disables). Embeddings stored for that model are
  // reused, all other notes are queued and re-embedded in the background.
  void set_embedder(std::unique_ptr<Embedder> embedder);

  void note_changed(int64_t id);
  void note_removed(int64_t id);
  // Told about the same notes, also without a model (the passage index). Set before anything can change notes.
  void set_listener(std::function<void(int64_t)> changed, std::function<void(int64_t)> removed) {
    on_changed_ = std::move(changed), on_removed_ = std::move(removed);
  }

  Scored similar(int64_t id, size_t k);
  // The pairs the user does not find similar have changed. `relink`: also look for new links.
  void unlike_changed(bool relink);
  // The vectors of a note's passages, as the passage index keeps them. Links are only updated by passages_done().
  void set_passages(int64_t id, const std::string& model, std::vector<std::vector<int8_t>> passages);
  void passages_done();
  // Which passage of one note is closest to which of the other.
  std::pair<size_t, size_t> closest(const std::vector<std::vector<int8_t>>& a, const std::vector<std::vector<int8_t>>& b);
  Scored search(const std::string& query, size_t k);

  // Embeddings of arbitrary texts (same space as the notes), e.g. to compare passages. Empty if disabled.
  std::vector<std::vector<float>> embed_all(const std::vector<std::string>& texts);
  // The same for something the user searches for (e5-style models treat queries differently).
  std::vector<float> embed_query(const std::string& query);
  float link_threshold() const {
    auto e = current();
    return e ? e->link_threshold() : 0.5f;
  }
  // Threshold for the scores of similar() and the semantic graph edges (note against note).
  float note_threshold() const {
    auto e = current();
    return e ? note_threshold(*e) : 0.5f;
  }

  bool enabled() const { return current() != nullptr; }
  std::string model() const {
    auto e = current();
    return e ? e->name() : "";
  }
  size_t indexed();
  size_t pending();

 private:
  std::shared_ptr<Embedder> current() const {
    std::lock_guard lock(model_mu_);
    return embedder_;
  }
  static float note_threshold(const Embedder& e);
  void build_index(const std::shared_ptr<Embedder>& e);
  void worker();
  void process(int64_t id);
  void index_put(int64_t id, const std::vector<float>& v);
  Scored knn(const std::vector<float>& v, size_t k, int64_t exclude);
  std::vector<float> centre() const;  // needs index_mu_
  std::shared_ptr<const SimilarNotes> notes(bool fresh = false);
  void refresh(const std::shared_ptr<Embedder>& e, const std::set<int64_t>& ids, bool with_links);
  Scored similar_here(const SimilarNotes& notes, int64_t id, size_t k) const;  // needs index_mu_
  void relink_all();

  NoteStore& store_;
  std::function<void(int64_t)> on_changed_, on_removed_;
  mutable std::mutex model_mu_;
  std::shared_ptr<Embedder> embedder_;
  std::mutex embed_mu_;  // Embedder is not re-entrant

  std::mutex index_mu_;
  std::unique_ptr<hnswlib::InnerProductSpace> space_;
  std::unique_ptr<hnswlib::HierarchicalNSW<float>> hnsw_;
  std::unordered_map<int64_t, std::vector<float>> vectors_;
  std::unordered_map<int64_t, std::vector<std::vector<int8_t>>> passages_;  // of notes with more than one
  std::string passages_model_;
  std::vector<float> background_;  // mean embedding of unrelated texts; empty = notes are compared as they are
  SimilarNotes::Space space_of_;   // without the centre, which changes with the notes
  std::shared_ptr<SimilarNotes> notes_;  // replaced as a whole or, by the worker, changed; null = has to be made
  std::mutex notes_mu_;                  // taken before index_mu_ by whoever makes or changes it
  size_t capacity_ = 0;
  size_t dim_ = 0;

  std::mutex queue_mu_;
  std::condition_variable queue_cv_;
  std::map<int64_t, int64_t> queue_;  // note id -> earliest processing time (ms)
  std::set<int64_t> refresh_;   // notes whose passages have changed
  bool passages_done_ = false;
  bool relink_ = false;         // recompute the semantic links of all notes
  size_t linked_notes_ = 0;     // number of notes at the last relink (worker thread only)
  bool stop_ = false;
  std::thread thread_;
};
