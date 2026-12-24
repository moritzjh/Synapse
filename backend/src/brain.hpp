#pragma once

#include <json.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "db.hpp"
#include "service.hpp"

// "Second brain" mode: capture into an inbox, sort it into projects, areas, resources and archive, and see
// the active projects. Off until the user turns it on.
//
// Everything stays ordinary folders and notes. Each category has a home folder whose subfolders belong to
// it, and any other folder can be given a category where it is. What Markdown has no place for (which folder
// means what, the goal and end date of a project) is kept in a small database next to the notes' one.
class Brain {
 public:
  Brain(NoteStore& store, Vault& vault, Service& svc, const std::string& db_path);

  // {on, wiki}; when on also {homes, folders, inbox, projects, areas, resources, archive, loose}
  int64_t changes();  // another number: the settings changed
  nlohmann::json overview();
  // {on?, wiki?, homes?: {inbox, projects, areas, resources, archive}, folders?: {path: category}, lang?}
  nlohmann::json set_options(const nlohmann::json& body);
  // {text, title?, lang?} → {id}. A thought or a link becomes a note in the inbox.
  // `uid`: the id a thought got on a phone without a connection (offline.hpp). That one is kept in any case, at the
  // top of the vault while the mode is off.
  nlohmann::json capture(const nlohmann::json& body, const std::string& uid = "");
  // Folders a note of the inbox may belong to, best first: [{path, category, because}]
  nlohmann::json suggest(int64_t note_id);

  nlohmann::json create_project(const nlohmann::json& body);  // {name, goal?, due?} → {path}
  nlohmann::json update_project(const nlohmann::json& body);  // {path, goal, due}
  nlohmann::json archive(const nlohmann::json& body);         // {path} of a project, area or resource → {path} in the archive
  nlohmann::json reopen(const nlohmann::json& body);          // back to where it was

  // A folder was renamed or moved in the app: it keeps its meaning.
  void follow_folder(const std::string& from, const std::string& to);

 private:
  nlohmann::json load();  // needs mu_
  void save(const nlohmann::json& data);
  nlohmann::json snapshot();
  std::map<std::string, std::string> categories(const nlohmann::json& data);  // folder → category
  nlohmann::json detected(const std::string& lang);

  NoteStore& store_;
  Vault& vault_;
  Service& svc_;
  std::mutex mu_;       // db_
  std::mutex move_mu_;  // one move at a time
  std::unique_ptr<Db> db_;
};
