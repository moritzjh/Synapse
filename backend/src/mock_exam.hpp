#pragma once

#include <cstdint>
#include <json.hpp>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "note_store.hpp"

// Mock exams: a timed test over the cards of an exam's notes. The questions are copied when the
// test starts, so a later edit of a note changes neither a running test nor an old result.
//
//   running  → answers can be saved, nobody (not even the API) is shown the solutions
//   finished → solutions are visible, every question gets a grade; the clear cases are pre-graded
//
// Results only change the review schedule when the user asks for it, once per test: a test is
// often taken with notes open or stopped halfway, and that must not quietly spoil the schedule.
namespace mock_exam {

enum Grade : int { Wrong = 0, Partly = 1, Right = 2 };

// How many questions the cards allow. A "Term :: Definition" line makes two cards, but asking
// both in one test would give the answer away, so it counts once.
int question_count(const std::vector<Card>& cards);

// Draws up to `count` cards: every note gets its share, weak cards are more likely, strong ones stay possible.
std::vector<Card> draw(const std::vector<Card>& cards, int count, int64_t now_ms, std::mt19937& rng);

// Grade of an answer where a comparison can tell; nullopt = the user decides.
// `answer` is a string, or one string per gap / covered area.
std::optional<int> check(const std::string& kind, const nlohmann::json& data, const nlohmann::json& answer);

// Card data without anything that gives the answer away.
nlohmann::json without_answer(const std::string& kind, const nlohmann::json& data);

}  // namespace mock_exam
