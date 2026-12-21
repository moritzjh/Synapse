# Device sync: design

How two copies of Synapse can keep each other up to date. **The transfer itself is not built yet.** What exists is
the base it needs: stable ids, a change log and earlier versions of every note (`backend/src/history.*`).
"Exists" and "to build" are marked below.

Goals, in this order:

1. No text is ever lost, not even if both devices change the same note offline.
2. Reviews done on either device count on both.
3. It works between devices that only sometimes see each other. No central server is needed.

## Ids (exists)

| Thing | Id | Note |
|---|---|---|
| Note | `notes.uid`, 128 random bits | survives renaming, moving, deleting and restoring; only in the database, never in the Markdown file |
| Exam | `exams.uid`, 128 random bits | |
| Card | `<note uid>/<card key>` | the key comes from the card's kind and question |
| Review | card id + `ts` | see "Reviews" |
| Folder colour, icon | folder path | |
| Folder event | a random id of its own | |
| Attachment | its file name | |

`notes.id`, `cards.id` and `exams.id` are local numbers. **They never travel**: SQLite may use them again after a
deletion, and two devices give the same number to different notes. The same is true for the `synapse-id` line in
Markdown files. It holds the local number, so a transferred note is sent without it and gets the receiver's own.

## Change log (exists)

Table `changes(seq, kind, uid, op, at, data)`, filled by SQLite triggers, so no code path can forget it.

- `seq` only ever goes up and is never used again.
- There is one row per thing. Another change replaces the row by one with a new, higher `seq`. The log therefore grows with
  the number of things, not of edits, and whoever has read everything up to `seq` just asks for what comes after.
- Deletions stay in the log as rows with `op = delete` (tombstones).
- `kind` is `note` (text, title, folder), `card` (a review), `exam` (including its notes), `folder_meta` or `folder`.
- Folder events (`create`, `move`, `delete`, with `{from, to}`) are never merged, because their order matters.
- The log says *that* something changed, never *what*. The current state is read when it is sent.

`at` is the wall clock. It is only used to break ties, because clocks of two devices differ. Order comes from `seq`.

## Exchange (to build)

Each device gets a random device id and remembers, per partner:

| Table | Contents |
|---|---|
| `sync_peers` | device id, name, the last `seq` received from it, the last own `seq` it confirmed |
| `sync_base` | per partner and note uid: hash and version id of the text both had after the last exchange |

One round, started by either side:

1. "Give me everything after `seq` N." The answer is a page of changes, each with the current state of the thing.
2. The receiver applies one page in one transaction and saves the new cursor in the same transaction. An interruption
   repeats a page at worst, so applying a change twice must have no effect. All rules below fulfil that.
3. The same in the other direction.

Applying a change fires the triggers and puts it into the receiver's own log. That is wanted, as a third device can get it
from there. To stop an echo, a note is skipped if its hash equals the one in `sync_base`.

The first round with a new partner has no cursor and goes through everything. If notes with different uids have the same
path *and* the same text (both started from a copy of the same folder), they become one note: the smaller uid wins, and
reviews of both are joined. Same path but different text: both notes are kept, one gets a new name.

A copied vault folder contains the database and with it the device id. Two devices with one id would skip each other's
changes. The device id is therefore stored in the settings folder of the computer and not in the vault. If the database
was last used with another device id, all cursors are dropped and the next round starts from the beginning.

A database restored from a backup has a lower `seq` than the partner has already seen. The partner notices (`seq` of the
answer is below its cursor) and also starts from the beginning.

## Merging

### Notes

Base **B** is the text from `sync_base`, **L** the local text, **R** the received one. All comparisons use the hash of title and
content that `note_versions` already stores.

| Situation | Result |
|---|---|
| L = R | nothing to do |
| L = B | take R; L is kept as a version first |
| R = B | keep L; the partner gets it in the other direction |
| both changed | three-way merge |
| no base known | both are kept |

**Three-way merge** works on top-level blocks of the note (paragraph, list item, table row, database entry by its id), not on
characters. Blocks that only one side changed are taken from that side. If both changed the *same* block, no side wins by
itself: both blocks are kept, one after the other, with a short remark between them that the app shows as "changed on two devices".
The title and the folder are merged as fields of their own; if both changed, the later `at` wins, and the other title is in the versions.

If the result is not certain (the document cannot be read, or more than half of the blocks are in conflict), the received
text becomes a separate note "Title (from <device>)" beside the local one.

Before every change made by sync, the local text is kept as a version, whatever the ten-minute rule says
(`SaveInfo.keep`). So a bad merge can be undone from "History".

To make the merge possible, B must still exist. **Versions named in `sync_base` must be left out of thinning and of the size
limit** (to build: one condition in `History::thin` and `History::prune`). A base is freed when both sides have confirmed a
newer one or the partner is removed. If a base is missing, the rule "both are kept" applies.

**Deleted on one side:** if the other side has not changed the note since B, it goes to that device's trash. If it has, the change
wins, the note stays and comes back on the first device. Deleting for good is never transferred; every device empties its own trash.

**Database entries** in a note have their own ids and are merged cell by cell. Views are merged by their id.

### Reviews and learning progress

`review_log` is only ever added to, so merging is a union. The key is note uid, card key and `ts` (milliseconds); the same review
received twice is one row. To build: a unique index on `(card_id, ts)`, after joining possible duplicates.

The schedule of a card (`stability`, `due` …) is *not* transferred. After new reviews arrived, it is calculated again by
replaying all reviews of the card in the order of `ts`. Two devices with the same reviews then get the same schedule, whatever the
order of arrival. This needs one step on both sides that must give the same result, so the replay has to use the same
FSRS parameters. Cards with a progress but no reviews (imports from Anki) send their first state as a starting point.

Reviews can arrive before the note, or for a card whose question was since changed. They go to `card_memory`, which exists and gives a
card its progress back as soon as it appears in the note.

"Explain" attempts are handled like reviews: note uid + `ts`. They are not in the change log yet (to build: one trigger).

### Exams

Name and date: the later change wins. The list of notes is merged as a set against the last common one, so notes that were added
on both devices are all in. An exam deleted here and changed there stays.

### Folders

Folders have no id; they are the paths of notes. A moved folder changes the path of each note in it, and those changes are in the
log. The folder event only carries what notes cannot: empty folders, and the folder's colour and icon. It is applied before the notes of the same page.
If two devices moved the same folder to different places, the later one wins for each note. Nothing is lost, as only places differ.

### Attachments

Files get a random name when uploaded and are never changed afterwards. So there are no conflicts: a device asks for the files that its
notes name and it does not have, checks size and type like for an upload, and stores them under the same name. If the name exists
with other contents, the file gets a new name and the received note is adapted. Files that no note names are not deleted by sync.

### Settings

Only the study settings (new cards per day, desired retention) are transferred; the later change wins.
**Never transferred:** the AI key and provider, the vault path, passwords, paired devices, installed models, language and theme.

## Trust

Sync uses what "Use on other devices" already has (`backend/src/access.*`):

- A device is paired once with a code that is valid for five minutes, and gets a random 256-bit token. Only its SHA-256 is stored.
- The person can remove a device at any time. Its cursor and bases are removed with it.
- A paired device counts as `limited`: it may read and change notes, but not manage access, the vault or the AI, and it
  cannot delete anything for good.

To build on top of it:

- A separate permission "may sync". A phone that opens Synapse in a browser does not need the whole log. The routes `/api/sync/*`
  go through the same `guard` as all others and accept nothing but such a device.
- Both sides agree: device A gets a token for B, and B one for A.
- In a home network the connection is plain HTTP today. A sync token gives access to all notes, so sync needs either HTTPS or
  its own encryption with a key agreed on during pairing (the pairing code shown on the screen confirms it). **This has
  to be decided before the transfer is built.**

A paired device is trusted with the notes, but its data is still checked like data from a stranger, as it could be damaged or
taken over:

- limits for the size of a page, a note, an attachment and for nesting
- uids are exactly 32 hex characters; paths go through the same check as those of the app, so nothing outside the vault or in
  hidden folders can be written; attachment names are only the ones Synapse creates itself
- a `seq` or `at` far in the future is cut to the present, so that a wrong clock does not win for ever
- content is stored as a document, never as HTML
- since each change keeps a version first, a device that sends nonsense can be removed and the notes restored. If one round would delete
  more than a quarter of all notes, it stops and asks.

## What exists and what is missing

| | |
|---|---|
| exists | uids, change log with deletions and folder moves, versions with hashes, trash, memory for card progress, pairing |
| to build | device id, `sync_peers`, `sync_base` and its protection from thinning, `/api/sync/*`, three-way merge, replaying reviews, trigger for "Explain" attempts, study settings with a time, encryption |

The change log is not reachable from outside yet. `NoteStore::changes(since, limit)` reads it.

## Tests the transfer needs

- Two vaults with random edits on both sides, exchanged in random order and with interruptions: both end up the same, and each
  block that was ever written is in a note or a version.
- The same page applied twice changes nothing.
- Deleted here, changed there. Renamed here, moved there. Same card studied on both.
- Damaged and oversized input, wrong uids, paths with `..`.
