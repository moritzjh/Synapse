#pragma once

#include <optional>
#include <string>

// "2026-12-21": a day that exists, in the form Obsidian uses for daily notes.
struct Day {
  int year, month, day;
  static std::optional<Day> parse(const std::string& iso);
  std::string iso() const;
};
