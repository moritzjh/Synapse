#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

// What is known about a model for comparing notes with each other. Measured with scripts/model-eval.
struct NoteModel {
  std::vector<float> in, out;  // rows of `dim` numbers: v + sum(out * (in · v)) says more about the topic than v
};
std::optional<NoteModel> note_model(const std::string& name, size_t dim);
// Two notes from this similarity on are shown as similar.
std::optional<float> note_model_threshold(const std::string& name, size_t dim);
