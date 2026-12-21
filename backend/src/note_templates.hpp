#pragma once

#include <json.hpp>
#include <optional>
#include <string>

// "2026-12-21": a day that exists, in the form Obsidian uses for daily notes.
struct Day {
  int year, month, day;
  static std::optional<Day> parse(const std::string& iso);
  std::string iso() const;
};

// Fills in {{date}}, {{time}}, {{title}}, {{yesterday}} and {{tomorrow}}, also with an Obsidian format such as
// {{date:dddd, D. MMMM YYYY}}. Any other {{…}} stays: that is a gap for a flashcard.
struct TemplateValues {
  std::string title;
  Day day;
  int hour = 0, minute = 0;
  bool german = true;  // names of days and months
};
std::string fill_template(const std::string& text, const TemplateValues& v);
// The same for a whole document. Databases get new ids, so two copies stay independent.
nlohmann::json fill_template_doc(nlohmann::json doc, const TemplateValues& v);
