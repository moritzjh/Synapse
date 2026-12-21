#include <algorithm>
#include <iostream>
#include <set>

#include "content.hpp"
#include "markdown.hpp"
#include "service.hpp"

using json = nlohmann::json;

// Earlier versions and the trash. Notes deleted since there is a history come from the database, with
// everything that belongs to them; older ones (or those of Obsidian) are just files in .trash.

namespace {

json version_json(const Version& v) {
  return {{"id", v.id}, {"at", v.at}, {"reason", v.reason}, {"title", v.title}, {"size", v.size}};
}

std::string parent_of(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? "" : path.substr(0, slash);
}

json trash_json(const DeletedNote& d) {
  // .trash/Bio 2/Zellen/Kern.md, deleted with .trash/Bio 2, was Uni/Bio/Zellen/Kern.md → the folder was Uni/Bio
  const size_t below = d.trash.size() - std::min(d.trash.size(), d.batch.size());
  const std::string batch_name = d.batch.empty() || below > d.path.size() ? "" : d.path.substr(0, d.path.size() - below);
  return {{"key", d.uid}, {"title", d.title}, {"folder", parent_of(d.path)}, {"batch", d.batch}, {"batch_name", batch_name}, {"at", d.at}};
}

json trash_json(const Vault::TrashFile& f) {
  return {{"key", f.path}, {"title", f.title}, {"folder", f.folder}, {"batch", ""}, {"batch_name", ""}, {"at", f.at}};
}

std::vector<std::string> key_list(const json& keys) {
  if (!keys.is_array() || keys.empty() || keys.size() > 1000) throw ServiceError(400, "keys must be a list");
  std::vector<std::string> out;
  for (const auto& k : keys) {
    if (!k.is_string()) throw ServiceError(400, "keys must be strings");
    out.push_back(k.get<std::string>());
  }
  return out;
}

}  // namespace

json Service::versions(int64_t id) {
  if (store_.uid(id).empty()) throw ServiceError(404, "note not found");
  json a = json::array();
  for (const auto& v : store_.versions(id)) a.push_back(version_json(v));
  return a;
}

json Service::version(int64_t id, int64_t version) {
  auto v = store_.version(id, version);
  if (!v) throw ServiceError(404, "version not found");
  json j = version_json(v->first);
  j["content"] = v->second;
  return j;
}

json Service::restore_version(int64_t id, int64_t version) {
  auto n = store_.get(id);
  auto v = store_.version(id, version);
  if (!n || !v) throw ServiceError(404, "version not found");
  // The title stays: links from other notes use it, and it is not what people come back for.
  const std::string title = n->title.empty() ? v->first.title : n->title;
  int64_t undo = 0;
  SaveInfo info{"restore", true, 0, &undo};
  json j = update_note(id, title, v->second, info);
  j["undo"] = undo;
  return j;
}

void Service::keep_version(int64_t id, const std::string& reason) {
  if (reason != "ai" && reason != "import") throw ServiceError(400, "unknown reason");
  if (!store_.keep_version(id, reason)) throw ServiceError(404, "note not found");
}

json Service::trash() {
  json a = json::array();
  std::set<std::string> known;
  for (const auto& d : store_.trash()) {
    a.push_back(trash_json(d));
    known.insert(d.trash);
  }
  for (const auto& f : vault_.trash_files())
    if (!known.count(f.path)) a.push_back(trash_json(f));
  std::stable_sort(a.begin(), a.end(), [](const json& x, const json& y) { return x["at"].get<int64_t>() > y["at"].get<int64_t>(); });
  return a;
}

json Service::trash_item(const std::string& key) {
  if (auto d = store_.trashed(key)) {
    json j = trash_json(d->first);
    j["content"] = d->second;
    return j;
  }
  if (auto f = vault_.read_trash(key)) {
    json j = trash_json(*f);
    j["content"] = markdown_to_doc(f->body).dump();
    return j;
  }
  throw ServiceError(404, "not in the trash");
}

json Service::restore_trash(const json& keys) {
  json restored = json::array();
  int failed = 0;
  for (const auto& key : key_list(keys)) {
    try {
      json item = trash_item(key);
      auto d = store_.trashed(key);
      const std::string content = item["content"], folder = item["folder"];
      doc_to_markdown(parse_content(content));  // a file that cannot be written again must not become a note
      const Note n = store_.create(item["title"], content, d ? key : "");
      semantic_.note_changed(n.id);
      vault_.restore_note(n.id, folder, d ? d->first.trash : key);
      restored.push_back(n.id);
    } catch (const std::exception& e) {
      std::cerr << "cannot restore a note: " << e.what() << "\n";
      ++failed;
    }
  }
  return {{"restored", restored}, {"failed", failed}};
}

int Service::purge_trash(const json& keys) {
  std::vector<std::string> list;
  if (keys == "all") {
    for (const auto& t : trash()) list.push_back(t["key"]);
  } else {
    list = key_list(keys);
  }
  std::set<std::string> files;
  for (const auto& f : vault_.trash_files()) files.insert(f.path);
  int removed = 0;
  for (const auto& key : list) {
    if (auto d = store_.trashed(key)) {
      if (!d->first.trash.empty()) vault_.remove_trash(d->first.trash);
      store_.purge(key);
    } else if (files.count(key)) {
      vault_.remove_trash(key);
    } else {
      continue;
    }
    ++removed;
  }
  return removed;
}
