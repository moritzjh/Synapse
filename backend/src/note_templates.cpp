#include "note_templates.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>

#include "service.hpp"

using json = nlohmann::json;

std::optional<Day> Day::parse(const std::string& s) {
  if (s.size() != 10 || s[4] != '-' || s[7] != '-') return std::nullopt;
  for (size_t i : {0, 1, 2, 3, 5, 6, 8, 9})
    if (s[i] < '0' || s[i] > '9') return std::nullopt;
  const Day d{std::stoi(s.substr(0, 4)), std::stoi(s.substr(5, 2)), std::stoi(s.substr(8, 2))};
  namespace ch = std::chrono;
  const ch::year_month_day ymd{ch::year(d.year), ch::month(unsigned(d.month)), ch::day(unsigned(d.day))};
  if (d.year < 1000 || !ymd.ok()) return std::nullopt;
  return d;
}

std::string Day::iso() const {
  char buf[40];
  std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", year, month, day);
  return buf;
}

namespace {

// Folder for daily notes until the user chooses one, German and English.
constexpr const char* kDailyFolders[] = {"Tagebuch", "Journal"};

std::string checked_folder(const std::string& raw) {
  if (raw.size() > 500 || raw.find('\0') != std::string::npos) throw ServiceError(400, "folder name too long");
  return Vault::clean_folder(raw);
}

}  // namespace

// ---- options -------------------------------------------------------------------

Service::NoteOptions Service::note_options() {
  std::lock_guard lock(study_mu_);
  return note_options_;
}

void Service::set_note_options(NoteOptions o) {
  o.daily_folder = checked_folder(o.daily_folder);
  {
    std::lock_guard lock(study_mu_);
    note_options_ = o;
  }
  if (on_note_options) on_note_options(o);
}

// A folder that was renamed or moved in the app stays the folder for daily notes.
void Service::follow_folder(const std::string& from, const std::string& to) {
  NoteOptions o = note_options();
  auto moved = [&](std::string& path) {
    if (path != from && path.rfind(from + "/", 0) != 0) return false;
    path = to + path.substr(from.size());
    return true;
  };
  if (moved(o.daily_folder)) set_note_options(o);
}

// ---- daily notes ---------------------------------------------------------------

json Service::open_daily(const std::string& date, const std::string& lang) {
  const auto day = Day::parse(date);
  if (!day) throw ServiceError(400, "date must be YYYY-MM-DD");
  // Phone and computer may ask at the same moment: the second one waits and finds the note.
  std::lock_guard lock(daily_mu_);
  NoteOptions o = note_options();
  if (o.daily_folder.empty()) {
    const auto folders = vault_.folders();
    o.daily_folder = kDailyFolders[lang == "en"];
    for (const char* f : kDailyFolders)
      if (std::find(folders.begin(), folders.end(), f) != folders.end()) o.daily_folder = f;
    try {
      set_note_options(o);  // from now on the same folder, whatever language another device uses
    } catch (const std::exception& e) {
      std::cerr << "could not save the folder for daily notes: " << e.what() << "\n";
    }
  }

  // In its folder, else anywhere: the note may have been moved, or written before the folder was changed.
  const std::string path = o.daily_folder + "/" + date + ".md";
  auto find = [&]() -> std::optional<NoteSummary> {
    std::optional<NoteSummary> other;
    for (const auto& n : store_.list()) {
      if (n.path == path) return n;
      if (n.title == date) other = n;
    }
    return other;
  };
  auto note = find();
  if (!note) {
    try {
      vault_.scan();  // perhaps Obsidian or a sync tool put the file there a second ago
    } catch (const std::exception& e) {
      std::cerr << "vault scan failed: " << e.what() << "\n";
    }
    note = find();
  }
  if (note) return {{"id", note->id}, {"created", false}};
  return {{"id", create_note(date, "", o.daily_folder)["id"]}, {"created", true}};
}
