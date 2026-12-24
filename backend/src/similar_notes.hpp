#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

// Which notes are about the same thing, given their embeddings. Only arithmetic: no model, no database, no threads.
//
// Two notes are compared by their passages: how well does each passage of one find its like in the other, averaged
// over both. For speed, only the notes that are closest as a whole are compared that way.
//
// A note that is a little like everything (a list, a diary, one more note of a large subject) would be shown everywhere.
// So a part of how close its 9th to 16th nearest notes still are (the crowd) is taken off. The nearest eight do not count,
// they may well belong together, so small vaults are not touched. The idea is that of CSLS (Conneau et al., 2018).
//
// The user's own vault counts, too: what is similar to a note I linked is a little closer to me, and what is similar
// to a note that "does not fit" a little further away. Both only move a pair by a fifth of a similarity that is there,
// so a vault without links behaves as if this did not exist, and wrong links do little harm.
class SimilarNotes {
 public:
  using Id = int64_t;
  using Scored = std::vector<std::pair<Id, float>>;
  using Pairs = std::vector<std::pair<Id, Id>>;

  // How vectors are changed before they are compared. Everything may be empty.
  struct Space {
    std::vector<float> centre;    // what all vectors have in common
    std::vector<float> language;  // unit vector
    std::vector<float> in, out;   // see NoteModel
    float crowd_share = 0;        // how much of the crowd around two notes is taken off their similarity
    std::vector<float> place(std::vector<float> v) const;
  };

  SimilarNotes() = default;
  // `notes`: a vector for each note, of the length of `space.centre`, or all of the same length if that is empty.
  SimilarNotes(const std::unordered_map<Id, std::vector<float>>& notes, Space space, float threshold);
  void set_passages(Id note, const std::vector<std::vector<int8_t>>& passages);  // one or none: the note's own vector is used
  void put(Id note, const std::vector<float>& vector);  // a new or changed note; its passages have to be set again
  void set_links(const Pairs& links);
  void set_unlike(const Pairs& pairs);

  // Best first, not below the threshold, without those that do not fit. Empty if the note is not known.
  Scored similar(Id note, size_t k) const;
  // similar() of every note, but faster. Stops early and returns false if `go_on` says so.
  // `crowds`: for set_crowds(), which makes similar() as fast as it is without them.
  bool all(size_t k, const std::function<void(Id, const Scored&)>& found, const std::function<bool()>& go_on, std::vector<float>* crowds = nullptr) const;
  void set_crowds(std::vector<float> crowds);

  size_t size() const { return ids_.size(); }
  // The two passages (their numbers) that are closest.
  static std::pair<size_t, size_t> closest(const Space& space, const std::vector<std::vector<int8_t>>& a, const std::vector<std::vector<int8_t>>& b);

 private:
  struct Passages {
    size_t count = 0;
    std::vector<int8_t> v;     // count × dim
    std::vector<float> scale;  // makes the product of two rows a cosine
  };
  using Near = std::vector<std::pair<float, uint32_t>>;

  void add(Passages& p, const std::vector<float>& placed) const;
  const float* row(size_t i) const { return whole_.data() + i * dim_; }
  float between(size_t a, size_t b) const;
  Near nearest(size_t i) const;
  static float crowd(const Near& near);
  Scored rank(size_t i, size_t k, const std::function<const Near&(size_t)>& near, const std::function<float(size_t)>& crowd_of) const;
  std::vector<std::vector<uint32_t>> neighbours(const Pairs& pairs) const;

  Space space_;
  float threshold_ = 0;
  size_t dim_ = 0;
  std::vector<Id> ids_;
  std::unordered_map<Id, uint32_t> index_;
  std::vector<float> whole_;         // size() × dim
  std::vector<Passages> passages_;   // empty for notes that are compared by their own vector
  std::vector<float> crowds_;        // of the first notes, below 0: not known
  std::vector<std::vector<uint32_t>> links_, unlike_;
};
