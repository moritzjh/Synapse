#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

// What is known about a model for comparing notes with each other. Measured with scripts/model-eval.
struct NoteModel {
  float threshold = 0;       // two notes from this similarity on are shown as similar
  std::vector<float> damp;   // rows of `dim` numbers: v - sum(row * (row · v)) says more about the topic than v
};
std::optional<NoteModel> note_model(const std::string& name, size_t dim);
