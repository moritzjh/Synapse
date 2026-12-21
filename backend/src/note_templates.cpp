#include "note_templates.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <random>

#include "content.hpp"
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

// ---- placeholders ----------------------------------------------------------------

namespace {

Day shifted(const Day& d, int days) {
  namespace ch = std::chrono;
  const ch::sys_days at = ch::sys_days(ch::year(d.year) / d.month / d.day) + ch::days(days);
  const ch::year_month_day r{at};
  return {int(r.year()), int(unsigned(r.month())), int(unsigned(r.day()))};
}

int weekday(const Day& d) {  // 0 = Sunday
  namespace ch = std::chrono;
  return int(ch::weekday(ch::sys_days(ch::year(d.year) / d.month / d.day)).c_encoding());
}

const char* const kDays[2][7] = {{"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"},
                                 {"Sonntag", "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag"}};
const char* const kMonths[2][12] = {
    {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"},
    {"Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember"}};

std::string padded(int n) { return (n < 10 ? "0" : "") + std::to_string(n); }

std::string ordinal(int n, bool german) {
  if (german) return std::to_string(n) + ".";
  const int last = n % 100 / 10 == 1 ? 0 : n % 10;
  return std::to_string(n) + (last == 1 ? "st" : last == 2 ? "nd" : last == 3 ? "rd" : "th");
}

// The parts of the moment.js format (used by Obsidian) that make sense in a note; longest first.
std::string formatted(const std::string& format, const Day& d, const TemplateValues& v) {
  const std::string day = kDays[v.german][weekday(d)], month = kMonths[v.german][d.month - 1];
  const int h12 = v.hour % 12 ? v.hour % 12 : 12;
  const std::pair<const char*, std::string> tokens[] = {
      {"YYYY", std::to_string(d.year)}, {"YY", padded(d.year % 100)},
      {"MMMM", month}, {"MMM", month == "März" ? month : month.substr(0, 3)}, {"MM", padded(d.month)}, {"M", std::to_string(d.month)},
      {"dddd", day}, {"ddd", day.substr(0, v.german ? 2 : 3)},
      {"DD", padded(d.day)}, {"Do", ordinal(d.day, v.german)}, {"D", std::to_string(d.day)},
      {"HH", padded(v.hour)}, {"H", std::to_string(v.hour)}, {"hh", padded(h12)}, {"h", std::to_string(h12)},
      {"mm", padded(v.minute)}, {"m", std::to_string(v.minute)}, {"ss", "00"},
      {"A", v.hour < 12 ? "AM" : "PM"}, {"a", v.hour < 12 ? "am" : "pm"}};
  std::string out;
  for (size_t i = 0; i < format.size();) {
    if (format[i] == '[')
      if (size_t close = format.find(']', i); close != std::string::npos) {  // [literal text]
        out += format.substr(i + 1, close - i - 1);
        i = close + 1;
        continue;
      }
    bool known = false;
    for (const auto& [token, value] : tokens)
      if (const size_t n = std::string(token).size(); format.compare(i, n, token) == 0) {
        out += value;
        i += n;
        known = true;
        break;
      }
    if (!known) out += format[i++];
  }
  return out;
}

std::string new_id() {
  static thread_local std::mt19937_64 rng{std::random_device{}()};
  std::string id;
  for (int i = 0; i < 8; ++i) id += "abcdefghijklmnopqrstuvwxyz0123456789"[rng() % 36];
  return id;
}

void fill_node(json& node, const TemplateValues& v) {
  if (!node.is_object()) return;
  if (node.value("type", "") == "database" && node.contains("attrs") && node["attrs"].is_object()) node["attrs"]["id"] = new_id();
  if (!node.contains("content") || !node["content"].is_array()) return;
  json content = json::array();
  for (auto& c : node["content"]) {
    if (c.is_object() && c.value("type", "") == "text" && c.contains("text") && c["text"].is_string()) {
      c["text"] = fill_template(c["text"].get<std::string>(), v);
      if (c["text"].get<std::string>().empty()) continue;  // the editor does not accept empty text
    } else {
      fill_node(c, v);
    }
    content.push_back(std::move(c));
  }
  node["content"] = std::move(content);
}

}  // namespace

std::string fill_template(const std::string& text, const TemplateValues& v) {
  std::string title = v.title;  // must not open a gap of its own
  for (const char* braces : {"{{", "}}"})
    for (size_t p; (p = title.find(braces)) != std::string::npos;) title.erase(p, 1);
  std::string out;
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t open = text.find("{{", pos);
    const size_t close = open == std::string::npos ? open : text.find("}}", open + 2);
    if (close == std::string::npos) break;
    std::string name = text.substr(open + 2, close - open - 2), format;
    if (size_t colon = name.find(':'); colon != std::string::npos) {
      format = name.substr(colon + 1);
      name.resize(colon);
    }
    std::erase(name, ' ');
    for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    out += text.substr(pos, open - pos);
    pos = close + 2;
    if (name == "title") out += title;
    else if (name == "date") out += formatted(format.empty() ? "YYYY-MM-DD" : format, v.day, v);
    else if (name == "time") out += formatted(format.empty() ? "HH:mm" : format, v.day, v);
    else if (name == "yesterday") out += formatted(format.empty() ? "YYYY-MM-DD" : format, shifted(v.day, -1), v);
    else if (name == "tomorrow") out += formatted(format.empty() ? "YYYY-MM-DD" : format, shifted(v.day, 1), v);
    else out += text.substr(open, pos - open);
  }
  return out + text.substr(pos);
}

json fill_template_doc(json doc, const TemplateValues& v) {
  fill_node(doc, v);
  return doc;
}

namespace {

// Both count as template folders until the user chooses one.
const std::vector<std::string> kTemplateFolders = {"Vorlagen", "Templates"};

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
  o.template_folder = checked_folder(o.template_folder);
  if (o.daily_template.size() > 1000) throw ServiceError(400, "template name too long");
  store_.set_template_folders(o.template_folder.empty() ? kTemplateFolders : std::vector<std::string>{o.template_folder});
  {
    std::lock_guard lock(study_mu_);
    note_options_ = o;
  }
  if (on_note_options) on_note_options(o);
}

std::vector<std::string> Service::template_folders() {
  const std::string own = note_options().template_folder;
  return own.empty() ? kTemplateFolders : std::vector<std::string>{own};
}

// A folder that was renamed or moved in the app keeps its meaning.
void Service::follow_folder(const std::string& from, const std::string& to) {
  NoteOptions o = note_options();
  auto moved = [&](std::string& path) {
    if (path != from && path.rfind(from + "/", 0) != 0) return false;
    path = to + path.substr(from.size());
    return true;
  };
  bool any = moved(o.daily_folder);
  any = moved(o.daily_template) || any;
  if (o.template_folder.empty()) {
    if (std::find(kTemplateFolders.begin(), kTemplateFolders.end(), from) != kTemplateFolders.end()) o.template_folder = to, any = true;
  } else {
    any = moved(o.template_folder) || any;
  }
  if (any) set_note_options(o);
}

// The same for the template of daily notes: `change` may rename or move note `id`.
void Service::follow_template(int64_t id, const std::function<void()>& change) {
  NoteOptions o = note_options();
  const bool ours = !o.daily_template.empty() && vault_.subpage_folder(id).value_or("") + ".md" == o.daily_template;
  change();
  if (!ours) return;
  if (auto path = vault_.subpage_folder(id); path && *path + ".md" != o.daily_template) {
    o.daily_template = *path + ".md";
    set_note_options(o);
  }
}

json Service::render_template(int64_t id, const std::string& title, const std::string& now, const std::string& lang) {
  auto n = store_.get(id);
  if (!n) throw ServiceError(404, "note not found");
  if (title.size() > 1000) throw ServiceError(400, "title too long");
  const auto day = Day::parse(now.substr(0, 10));
  auto digits = [&](size_t i) {
    const bool ok = now.size() == 16 && std::isdigit(static_cast<unsigned char>(now[i])) && std::isdigit(static_cast<unsigned char>(now[i + 1]));
    return ok ? (now[i] - '0') * 10 + now[i + 1] - '0' : 99;
  };
  if (!day || digits(11) > 23 || digits(14) > 59) throw ServiceError(400, "now must be YYYY-MM-DDTHH:MM");
  return {{"doc", fill_template_doc(parse_content(n->content), {title, *day, digits(11), digits(14), lang != "en"})}};
}

// ---- daily notes ---------------------------------------------------------------

json Service::open_daily(const std::string& date, const std::string& time, const std::string& lang) {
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

  std::string content;
  if (!o.daily_template.empty()) {
    for (const auto& n : store_.list())
      if (n.path == o.daily_template) content = render_template(n.id, date, date + "T" + time, lang)["doc"].dump();
  }
  return {{"id", create_note(date, content, o.daily_folder)["id"]}, {"created", true}};
}
