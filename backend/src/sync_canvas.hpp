#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

// What device sync has to know about the inside of a canvas (docs/SYNC_DESIGN.md, "Canvases").
// The texts are JSON Canvas files; anything that is not one gives nothing.
namespace sync_canvas {

// The key of a canvas: "Uni/Overview.canvas", spelled so that every system can store it.
bool is_path(const std::string& path);

struct Merged {
  std::string text;
  bool conflict = false;  // both changed the same words: `text` has ours, theirs must be kept beside it
};
// Three-way merge by card and arrow. `theirs_newer` decides about places and colours. Nothing if it is not certain.
std::optional<Merged> merge(const std::string& base, const std::string& ours, const std::string& theirs, bool theirs_newer);

bool same(const std::string& a, const std::string& b);  // only laid out differently

// Names of the attachments its cards show.
std::vector<std::string> files(const std::string& text);
// `name` returns the name an attachment has from now on.
std::string rename_files(const std::string& text, const std::function<std::string(const std::string&)>& name);

}  // namespace sync_canvas
