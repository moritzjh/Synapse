#include "note_model.hpp"

#include <cstdint>
#include <span>

#include "note_model_data.hpp"
#include "secrets.hpp"

namespace {

using Rows = std::span<const char* const>;

// Rows of `dim` signed bytes times their unit. The thresholds were chosen with scripts/model-eval/pairs.py on its tuning notes.
struct Known {
  const char* name;
  float threshold;
  size_t dim;
  float in_unit;
  Rows in;
  float out_unit;
  Rows out;  // empty: the same as `in`, taken off
};

const Known kKnown[] = {
    {"multilingual-e5-small-q8", .22f, 384, 0.0016527077f, kE5In, 0.0015138411f, kE5Out},
    {"bekko-embedding-v1-a25m", .21f, 384, 0.00155050226f, kBekkoIn, 0.00160296413f, kBekkoOut},
    {"paraphrase-multilingual-mpnet-q8", .28f, 768, 0.0019864808f, kMpnet, 0, {}},
};

std::vector<float> numbers(Rows rows, float unit) {
  std::vector<float> out;
  for (const char* row : rows)
    for (char c : secrets::base64_decode(row)) out.push_back(static_cast<float>(static_cast<int8_t>(c)) * unit);
  return out;
}

const Known* find(const std::string& name, size_t dim) {
  for (const auto& k : kKnown)
    if ((name == k.name || name + "-q8" == k.name) && dim == k.dim) return &k;  // "-q8": the same model, stored smaller
  return nullptr;
}

}  // namespace

std::optional<NoteModel> note_model(const std::string& name, size_t dim) {
  const Known* k = find(name, dim);
  if (!k) return std::nullopt;
  return NoteModel{numbers(k->in, k->in_unit), k->out.empty() ? numbers(k->in, -k->in_unit) : numbers(k->out, k->out_unit)};
}

std::optional<float> note_model_threshold(const std::string& name, size_t dim) {
  const Known* k = find(name, dim);
  return k ? std::optional(k->threshold) : std::nullopt;
}
