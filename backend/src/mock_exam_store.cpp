// Storage of mock exams (see mock_exam.hpp).
#include "note_store.hpp"

using json = nlohmann::json;

// New tables only, so this needs no schema version: old databases get them on the next start.
void NoteStore::create_mock_exam_tables() {
  db_.exec(R"sql(
    CREATE TABLE IF NOT EXISTS mock_tests (
      id           INTEGER PRIMARY KEY AUTOINCREMENT,
      exam_id      INTEGER NOT NULL REFERENCES exams(id) ON DELETE CASCADE,
      started_at   INTEGER NOT NULL,
      ends_at      INTEGER NOT NULL DEFAULT 0,  -- 0 = no time limit
      finished_at  INTEGER NOT NULL DEFAULT 0,  -- 0 = still running
      scheduled_at INTEGER NOT NULL DEFAULT 0   -- results were passed on to the review schedule
    );
    CREATE INDEX IF NOT EXISTS mock_tests_exam ON mock_tests(exam_id, started_at);
    -- at most one running test per exam, also when two devices press "start" together
    CREATE UNIQUE INDEX IF NOT EXISTS mock_tests_running ON mock_tests(exam_id) WHERE finished_at = 0;

    -- A copy of the card as it was asked. No reference to cards or notes: a result outlives them.
    CREATE TABLE IF NOT EXISTS mock_questions (
      test_id    INTEGER NOT NULL REFERENCES mock_tests(id) ON DELETE CASCADE,
      position   INTEGER NOT NULL,
      card_id    INTEGER NOT NULL,
      note_id    INTEGER NOT NULL,
      note_title TEXT NOT NULL,
      kind       TEXT NOT NULL,
      front      TEXT NOT NULL,
      data       TEXT NOT NULL,
      answer     TEXT NOT NULL DEFAULT '""',  -- JSON: a text, or one text per gap
      grade      INTEGER,                     -- 0 wrong, 1 partly, 2 right
      automatic  INTEGER NOT NULL DEFAULT 0,
      PRIMARY KEY (test_id, position)
    );
  )sql");
}

namespace {
constexpr const char* kSummary = R"sql(
  SELECT t.id, t.exam_id, t.started_at, t.ends_at, t.finished_at, t.scheduled_at,
         COUNT(q.position), COUNT(q.grade), COALESCE(SUM(q.grade), 0)
  FROM mock_tests t LEFT JOIN mock_questions q ON q.test_id = t.id
)sql";

MockTest row(Stmt& s) {
  return {s.col_int(0), s.col_int(1), s.col_int(2), s.col_int(3), s.col_int(4), s.col_int(5),
          static_cast<int>(s.col_int(6)), static_cast<int>(s.col_int(7)), static_cast<int>(s.col_int(8))};
}
}  // namespace

std::optional<int64_t> NoteStore::create_mock_test(int64_t exam_id, int64_t started_at, int64_t ends_at, const std::vector<Card>& cards) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, "INSERT OR IGNORE INTO mock_tests(exam_id, started_at, ends_at) VALUES (?, ?, ?)")
      .bind(1, exam_id).bind(2, started_at).bind(3, ends_at).run();
  if (sqlite3_changes(db_.handle()) == 0) return std::nullopt;
  const int64_t id = db_.last_insert_id();
  Stmt add(db_, "INSERT INTO mock_questions(test_id, position, card_id, note_id, note_title, kind, front, data) VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
  int64_t position = 0;
  for (const auto& c : cards) {
    add.bind(1, id).bind(2, position++).bind(3, c.id).bind(4, c.note_id).bind(5, c.note_title)
        .bind(6, c.kind).bind(7, c.front).bind(8, c.data.dump()).run();
    add.reset();
  }
  tx.commit();
  return id;
}

std::optional<MockTest> NoteStore::mock_test(int64_t id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, (std::string(kSummary) + " WHERE t.id = ? GROUP BY t.id").c_str());
  s.bind(1, id);
  if (!s.step()) return std::nullopt;
  return row(s);
}

std::vector<MockTest> NoteStore::mock_tests(int64_t exam_id) {
  std::lock_guard lock(mu_);
  Stmt s(db_, (std::string(kSummary) + " WHERE t.exam_id = ? GROUP BY t.id ORDER BY t.started_at DESC, t.id DESC").c_str());
  s.bind(1, exam_id);
  std::vector<MockTest> out;
  while (s.step()) out.push_back(row(s));
  return out;
}

std::vector<MockQuestion> NoteStore::mock_questions_locked(int64_t test_id) {
  Stmt s(db_, "SELECT position, card_id, note_id, note_title, kind, front, data, answer, grade, automatic FROM mock_questions WHERE test_id = ? ORDER BY position");
  s.bind(1, test_id);
  std::vector<MockQuestion> out;
  while (s.step()) {
    // SQL NULL has no length, 0 to 2 do
    const std::string grade = s.col_text(8);
    out.push_back({static_cast<int>(s.col_int(0)), s.col_int(1), s.col_int(2), s.col_text(3), s.col_text(4), s.col_text(5),
                   json::parse(s.col_text(6), nullptr, false), json::parse(s.col_text(7), nullptr, false),
                   grade.empty() ? std::nullopt : std::optional<int>(static_cast<int>(s.col_int(8))), s.col_int(9) != 0});
  }
  return out;
}

std::vector<MockQuestion> NoteStore::mock_questions(int64_t test_id) {
  std::lock_guard lock(mu_);
  return mock_questions_locked(test_id);
}

bool NoteStore::save_mock_answer(int64_t test_id, int position, const std::string& answer) {
  std::lock_guard lock(mu_);
  Stmt(db_, "UPDATE mock_questions SET answer = ? WHERE test_id = ? AND position = ? AND EXISTS (SELECT 1 FROM mock_tests WHERE id = test_id AND finished_at = 0)")
      .bind(1, answer).bind(2, test_id).bind(3, static_cast<int64_t>(position)).run();
  return sqlite3_changes(db_.handle()) > 0;
}

void NoteStore::finish_mock_test(int64_t id, int64_t at, const MockCheck& check) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt(db_, "UPDATE mock_tests SET finished_at = ? WHERE id = ? AND finished_at = 0").bind(1, at).bind(2, id).run();
  if (sqlite3_changes(db_.handle()) == 0) return;  // another device was faster
  for (const auto& q : mock_questions_locked(id))
    if (auto grade = check(q.kind, q.data, q.answer))
      Stmt(db_, "UPDATE mock_questions SET grade = ?, automatic = 1 WHERE test_id = ? AND position = ?")
          .bind(1, static_cast<int64_t>(*grade)).bind(2, id).bind(3, static_cast<int64_t>(q.position)).run();
  tx.commit();
}

void NoteStore::grade_mock_test(int64_t id, const std::vector<std::pair<int, int>>& grades) {
  std::lock_guard lock(mu_);
  Tx tx(db_);
  Stmt s(db_, "UPDATE mock_questions SET grade = ?, automatic = 0 WHERE test_id = ? AND position = ?");
  for (const auto& [position, grade] : grades) {
    s.bind(1, static_cast<int64_t>(grade)).bind(2, id).bind(3, static_cast<int64_t>(position)).run();
    s.reset();
  }
  tx.commit();
}

bool NoteStore::claim_mock_schedule(int64_t id, int64_t at) {
  std::lock_guard lock(mu_);
  Stmt(db_, "UPDATE mock_tests SET scheduled_at = ? WHERE id = ? AND scheduled_at = 0").bind(1, at).bind(2, id).run();
  return sqlite3_changes(db_.handle()) > 0;
}

bool NoteStore::delete_mock_test(int64_t id) {
  std::lock_guard lock(mu_);
  Stmt(db_, "DELETE FROM mock_tests WHERE id = ?").bind(1, id).run();
  return sqlite3_changes(db_.handle()) > 0;
}
