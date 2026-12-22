#pragma once

#include <json.hpp>
#include <optional>

// Three-way merge of note documents for device sync (docs/SYNC_DESIGN.md, "Merging").
//
// Works on blocks: paragraphs, list items, table rows, entries of a database. What only one side
// changed is taken from that side. If both changed the same block, both stay: the local one, followed
// by the other one in a box (callout of kind "conflict") that the editor offers to resolve.
namespace merge {

struct Result {
  nlohmann::json doc;
  int conflicts = 0;  // boxes that were added
};

// `theirs_newer` decides where only one value can stay (the colour of a box, a date in a table entry).
// Nothing if the result would not be certain: the caller then keeps two separate notes.
std::optional<Result> documents(const nlohmann::json& base, const nlohmann::json& ours, const nlohmann::json& theirs, bool theirs_newer);

// Equal apart from what the editor writes out and Markdown import leaves away (null and default attributes).
bool same(const nlohmann::json& a, const nlohmann::json& b);

constexpr const char* kConflict = "conflict";  // callout kind
int count_conflicts(const nlohmann::json& doc);

}  // namespace merge
