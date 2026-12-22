#pragma once

#include <json.hpp>
#include <mutex>
#include <string>

#include "brain.hpp"
#include "service.hpp"
#include "sync_store.hpp"

// Learning on a phone while this computer cannot be reached. The phone fetches a pack (the cards of the next days
// and the notes) and later delivers what happened meanwhile: ratings and new thoughts.
//
// An answer can get lost on the way, so everything may be delivered again: a rating is known by its card and the
// moment it was given, a thought by an id made on the phone. Nothing here changes or deletes a note.
class Offline {
 public:
  Offline(Service& svc, NoteStore& store, SyncStore& sync, Brain& brain) : svc_(svc), store_(store), sync_(sync), brain_(brain) {}

  // {vault, now, cards, new_today, new_per_day, notes: [{id, title, path, updated_at}]}, the most important notes first
  nlohmann::json pack();
  // {ids} → [{id, updated_at, content}], as many of them as fit into one answer, in the same order
  nlohmann::json notes(const nlohmann::json& body);
  // {vault, reviews?: [{ref, at, rating}], thoughts?: [{id, text}]} → {now, reviews: [status], thoughts: [{status, id?, title?}]}
  // status: ok | gone (there is no such card any more) | time (the clock of the phone is wrong) | bad
  nlohmann::json deliver(const nlohmann::json& body);

  static constexpr int kDays = 7;
  static constexpr int kMaxCards = 3000;
  static constexpr int64_t kMaxNoteBytes = 20 * 1024 * 1024;  // text of all notes together
  static constexpr size_t kMaxNotes = 3000;
  static constexpr int64_t kSkewMs = 5 * 60'000;
  static constexpr int64_t kOldestMs = 400ll * 86'400'000;

 private:
  Service& svc_;
  NoteStore& store_;
  SyncStore& sync_;
  Brain& brain_;
  std::mutex mu_;  // one delivery at a time
};

// How a card is named outside: the id of its note and a hash of its key, which contains the question. A phone may keep
// unsent ratings when it has to forget the notes.
std::string card_ref(const Card& c);
