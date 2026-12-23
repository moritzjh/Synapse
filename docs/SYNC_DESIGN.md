# Device sync: design

How two copies of Synapse keep each other up to date: two computers in the same network (or over Tailscale), or a computer
and the person's own Synapse server. Both cases use the same protocol.

| Code | What it does |
|---|---|
| `backend/src/history.*` | ids, change log, earlier versions, trash |
| `backend/src/sync_noise.*` | encryption: the Noise protocol on top of Monocypher |
| `backend/src/sync_net.*` | HTTP requests to the partner |
| `backend/src/sync_store.*` | what is read from and written to the database |
| `backend/src/sync_merge.*` | merging two versions of a note |
| `backend/src/sync_canvas.*` | merging two versions of a canvas |
| `backend/src/sync_apply.*` | the rules: who wins, attachments, folders. Knows nothing about networks |
| `backend/src/sync.*` | partners, pairing, sessions, when to sync |
| `frontend/src/sync/` | settings, notes with a conflict |

Goals, in this order:

1. No text is ever lost, not even if both devices change the same note offline.
2. Reviews done on either device count on both.
3. It works between devices that only sometimes see each other. No central server is needed.

## Ids

| Thing | Id | Note |
|---|---|---|
| Note | `notes.uid`, 128 random bits | survives renaming, moving, deleting and restoring; only in the database, never in the Markdown file |
| Exam | `exams.uid`, 128 random bits | |
| Card | `<note uid>/<card key>` | the key comes from the card's kind and question |
| Review | card id + `ts` | see "Reviews" |
| Folder colour, icon | folder path | |
| Folder event | a random id of its own | |
| Canvas | its path | a renamed one is a deleted and a new one |
| Attachment | its file name | |

`notes.id`, `cards.id` and `exams.id` are local numbers. **They never travel**: SQLite may use them again after a
deletion, and two devices give the same number to different notes. The same is true for the `synapse-id` line in
Markdown files. It holds the local number, so a transferred note is sent without it and gets the receiver's own.

## Change log

Table `changes(seq, kind, uid, op, at, data)`, filled by SQLite triggers, so no code path can forget it.

- `seq` only ever goes up and is never used again.
- There is one row per thing. Another change replaces the row by one with a new, higher `seq`. The log therefore grows with
  the number of things, not of edits, and whoever has read everything up to `seq` just asks for what comes after.
- Deletions stay in the log as rows with `op = delete` (tombstones).
- `kind` is `note` (text, title, folder), `card` (a review), `explain` (an attempt), `exam` (including its notes), `folder_meta` or `folder`.
- Folder events (`create`, `move`, `delete`, with `{from, to}`) are never merged, because their order matters.
- Canvases are files without a row in the database. Before every round both sides compare the files with `sync_canvas` and add rows of kind
  `canvas`. One only counts as deleted if the vault can be read and the file is certainly not there.
- The log says *that* something changed, never *what*. The current state is read when it is sent.

`at` is the wall clock. It is only used to break ties, because clocks of two devices differ. Order comes from `seq`.

## Exchange

### Two roles

The device on which the partner's address was entered **calls**; the other one only answers. The caller starts every round,
and it alone merges. The answering side takes a change only if it still has exactly what the change is based on
(compare and swap by hash); otherwise it answers with what it has now, and the caller decides again. So no text is ever
merged on two devices at once, which would give two different results.

A device can call one partner and be called by another, and have several of both.

### What travels

Everything is a *thing* with a key and a JSON value. `null` means that it does not exist (any more).

| Key | Value |
|---|---|
| `note:<uid>` | `{title, folder, content, created, updated}`, content is the document as JSON |
| `card:<uid>/<key>` | `{reviews: [[ts, rating]], state}` |
| `explain:<uid>` | `{attempts: [[ts, score]]}` |
| `exam:<uid>` | `{name, date, notes: [uid]}` |
| `meta:<folder>` | `{color, icon}` |
| `canvas:<path>` | `{text}`, the file |

The hash of a thing is the SHA-256 of its value, without the times of a note and without the schedule of a card that has
reviews. Links to subpages travel with the uid of the note and get the local number on arrival. If that note is not there
yet, the uid stays in the link until it is.

### What a device remembers

| Table | Contents |
|---|---|
| `sync_state` | the device this database belongs to, a random id of this vault |
| `sync_peers` | per partner: its vault and epoch, how far its change log was read (`got_notes`, `got_rest`), how far ours was sent (`sent`) |
| `sync_base` | per partner and thing: the hash here and there after the last exchange, and for notes and canvases the whole common text |
| `sync_todo` | things to send although their row in the change log is older |
| `sync_problems` | things that could not be transferred, and why |
| `sync_wait` | notes of an exam that have not arrived yet |
| `sync_seen` | the hashes of the last 100 states of each thing here, with their stamps (see "Stamps") |
| `sync_canvas` | the canvases as last seen, to find out what changed |
| `sync_copies` | notes and canvases that are a "second version" and wait for a decision |
| `sync_texts` | with more than one partner: the last 20 common texts per note |

The base of a merge is in `sync_base` itself. Thinning out old versions can therefore never take it away. A base is written
in the same transaction as the note, so an interruption cannot make a device believe something it has not done. The texts
of notes that were deleted for good are removed from these tables after the next round.

The partners themselves (name, public key, address) are in `sync.json` in the settings folder, not in the vault.

### One round

1. `hello`: protocol version, vault, epoch, number of notes, `seq`.
2. First time, or the partner has another vault open: stop and ask the person, showing the number of notes on both
   sides. After "yes" both devices copy their database to `.synapse/before-sync/` (the last three are kept).
3. `gone`: would this round delete more than a quarter of all notes and canvases (and at least 5), here or there? Then nothing is changed and
   the person is asked: carry it out, or keep the notes. Kept notes are sent (or fetched) again.
4. `pull` notes, page by page (4 MB). Each item is applied for itself and the cursor saved after each page.
5. `pull` the rest: reviews, attempts, exams, folder colours. Notes come first because the others refer to them.
6. `push` everything of our own that changed. `have` instead of `hash` as an answer means: it changed there meanwhile.
7. Folders, links to subpages, study settings, `done`.

Applying an item twice has no effect, so an interruption at any point only means that a part is repeated. A note or
file that is refused (too large, damaged) is listed as a problem and does not stop the others.

Things that a device just received are in its own change log, too. That is wanted: a third device can get them from there.
To stop the echo, a thing is skipped if its hash equals the one in `sync_base`. As soon as a side has told the other a newer state, that
entry no longer counts, otherwise going back to the old state (undo, moving a note back) would look like an echo.

### Stamps

Two devices only need the last common state. With three in a triangle that is not enough: A takes a new text from B while C still has the old
one, C hands the old one to B, B to A, and so on. Each of them sees a partner whose state changed while its own did not, and the two states
would go round for ever. So every state gets a *stamp*: the time of the change, but always higher than that of every state
this device has seen before (a Lamport clock). It travels with the thing. "Not changed here, changed there, so take theirs" does not hold if theirs is
a state this device already had **and** its stamp is lower: then ours came later and is sent instead. The answering
side refuses such a state for the same reason, and the caller takes over the later one. A state this device has never seen is
always taken, whatever its stamp, so a wrong clock cannot make anybody's new text disappear.

### When

About four seconds after the last change, otherwise every 30 seconds while the partner answers. If it does not, the
waiting time grows from half a minute to ten minutes. The answering side cannot start a round, so its changes arrive within 30 seconds.

### Copies and backups

- **A copied vault** contains the database and with it everything about partners. On start the device id in the database is
  compared with that of the settings folder. If they differ, all sync tables are emptied and the vault gets a new id.
- **A restored backup** has a lower `seq` than partners have already seen. `sync.json` remembers the highest `seq` handed out;
  if the database has less, the vault gets a new *epoch*. The partner notices, forgets all bases and compares everything
  again by the rules for "no base known" below.
- **The same file on both sides** (both started from a copy of one folder): same title, folder and Markdown but different
  uids. They become one note with the uid of the partner, and the reviews of both are joined.

## Merging

### Notes

Base **B** is the text from `sync_base`, **L** the text of the caller, **R** the received one.

| Situation | Result |
|---|---|
| L = R | nothing to do |
| L = B | take R |
| R = B | keep L; it is sent |
| both changed | three-way merge, the result is sent |
| no base, but R is among the earlier texts of L | keep L |
| no base, but L is among the earlier texts of R | take R |
| no base, but another common earlier text | three-way merge with it |
| no base and nothing in common | both are kept as two notes |

With three devices a newer text than B may have reached both by way of the third. The caller sends hashes of what
its note was since B, the partner says which it knows, and the newest one becomes the base.

**Three-way merge** works on blocks (paragraph, list item, table row, entry of a database), also inside lists, boxes and
tables. What only one side changed is taken from there. If one side deleted a block that the other changed, the changed one stays.
What both added stays, in both cases. If both changed the *same* block, both versions are kept: the one of the partner is put
into a box "Changed on two devices" (`> [!conflict]` in Markdown) below the other, with buttons to choose. In places where a box cannot be,
the block around it is kept twice. Characters inside one paragraph are not merged.

Title and folder are fields of their own. If both changed, the later one wins; the other title is in the versions.

If more than two blocks and more than half of the note are in conflict, or a document is too unusual to be merged, the received
text becomes a note of its own, "Title (name of the device)", beside the local one.

**Entries of a database** are merged cell by cell. If both sides wrote text into the same cell, the cell gets both texts with a slash between.
For choices, dates and numbers the later one wins; the other is in the versions of the note.

Before every change made by sync, the local text is kept as a version, so a bad merge can be undone from "History".

**Deleted on one side:** if the other side has not changed the note since B, it goes to the trash there. If it has, the change
wins, the note stays and comes back on the first device. Deleting for good is never transferred; every device empties its own trash.

### A note that is open in the editor

The editor sends the `updated_at` of the text it started from and an id of its window with every save. If anybody else wrote the
note since then (sync, a second window, a program), the server merges what was typed with it by the same rules and returns the result. The editor replaces only the blocks that differ, so
the cursor stays. If the person has typed on in the meantime, the next save is merged from there. The typed text is kept as a version, too.
If both cannot be brought together, the later save wins, the other text is in the versions and the window says so. The texts of the last saves are
in memory only: after a restart of the server a second window is merged if the text it started from is still a version.

If the note was deleted meanwhile, the save is answered with 410. The typed text goes to the trash with the note and comes back with it.

### Canvases

The same table as for notes, except that there are no earlier versions to look for a common text in. Both changed: three-way merge by card and
arrow (their `id`), then by field. For place, size and colour the later change wins. A card that one side deleted and the other changed stays, also
if an arrow that stays needs it. If both wrote in the same card, or there is no base, or cards have no usable ids, ours stays and the received
canvas is put beside it as "Name (name of the device)", listed in the settings like a second version of a note. A deleted canvas goes to `.trash`. A
file that is not a canvas (damaged, half written by another program) is reported and neither sent nor overwritten.

An open canvas notices that its file has changed when it saves, and merges with it.

### Reviews and learning progress

`review_log` is only ever added to, so merging is a union with the key note uid, card key and `ts` (milliseconds, unique
index). If one side already had all reviews, its schedule is taken as it is. Only if both had new ones, the schedule is
calculated again by replaying all reviews in the order of `ts`. The result does not depend on who does it, as long as the
desired retention is the same, which is transferred as well. Cards with progress but no reviews (from Anki) use their state as the start.
Reviews of cards that are not in the note (any more) go to `card_memory` and return together with the card.

"Explain" attempts are handled the same way. An item with a time more than a day ahead is refused and listed as a problem. The time is never
changed, because it is what tells two attempts apart.

### Exams

Name and date: the later change wins. The list of notes is merged as a set against the last common one, so notes that were added
on both devices are all in. An exam deleted here and changed there stays.

### Folders

Folders are the paths of notes, so moving one is a change of its notes. What is left are empty folders: a folder that was made is
made, and one that was removed is removed on the other side if nothing is in it. Colour and icon: the later change wins.

### "Does not fit"

Pairs of notes the user does not find similar (`unlike`, by note ids, smaller id first). They are few and small, so each round
exchanges all of them, but only with a partner that says `unlike` in its `hello`. The later change wins; taking a pair back is
a change, too (`active = 0`). With equal times "does not fit" wins.

### Attachments

A device fetches the files (pictures, PDFs) that a received note or canvas names and it does not have, *before* it writes the note, and offers the files
of a note before it sends that. Size (25 MB), name, type and SHA-256 are checked. If the name exists with other contents,
the file gets a new name and the note is adapted. Files that no note names are neither sent nor deleted.

### Settings

Only the study settings (new cards per day, desired retention) are transferred; the later change wins.

### Not transferred

- **Conversations with "Ask"** (`*.chats.db`), for now
- **Shared pages** (`*.shares.db`), on purpose: a link belongs to the server that hands it out. Syncing must never publish anything or
  take a link with its password to another device. The note itself is synced; the page stays as it was published
- `*.wiki.db`: the plan of an AI wiki, its sources and which note is which page. The pages are ordinary notes and are synced; the
  wiki can be continued only on the device where it was started
- `*.brain.db`: the inbox and method that were set up, and suggestions of the AI. The folders and notes themselves are synced
- `*.ocr.db`: recognised text of scans. Every device can make it again from the PDF, which is synced
- `*.sources.db`: the search index, made again on every device
- Highlights in PDFs need nothing of their own: they are kept in an ordinary note
- images and PDFs that a canvas shows from outside `attachments/`, and canvases with names that not every system can store
- results of mock exams
- earlier versions and the trash: each device has its own
- AI key and provider, vault path, passwords, paired devices, installed models, language, theme, folders for templates and daily notes

## Encryption

In a home network the connection is plain HTTP, and behind a reverse proxy the proxy sees everything. So the two copies encrypt
from end to end themselves. Nothing here is a cipher of our own: it is the
[Noise Protocol Framework](https://noiseprotocol.org/noise.html) (revision 34), with the names

- `Noise_XX_25519_ChaChaPoly_BLAKE2b` for pairing
- `Noise_IK_25519_ChaChaPoly_BLAKE2b` for sessions

on top of [Monocypher](https://monocypher.org) 4.0.2 (audited, BSD-2-Clause or CC0, copied unchanged to `backend/third_party/monocypher`).
The handshake is checked against public test vectors for Noise.

**Keys.** Each device has one X25519 key pair for all partners. The private key is in `sync.json`, sealed like the AI key with the
device key of the settings folder. The id of a partner is the first 16 bytes of the BLAKE2b hash of its public key, in hex.

### Pairing

One device *waits*: its owner pressed "Wait for a connection", which opens a window of ten minutes for one pairing. Without that,
every message is refused. All messages are `POST /api/sync/pair` with JSON `{pair, step, data}`, `data` in base64.
The prologue is `synapse-sync-1 pairing`. *h* is the handshake hash of Noise, which covers both keys and everything said.

| Step | Caller → waiting device | Answer |
|---|---|---|
| 1 | `e` | `e, ee, s, es`, sealed `{name, proto}` |
| 2 | `s, se`, sealed `{name}` | sealed commitment C = BLAKE2b("Synapse pairing commitment" ‖ h ‖ Nb) |
| 3 | sealed random Na (32 bytes) | sealed random Nb (32 bytes); the caller checks it against C |
| 4, repeated | sealed "yes" once the person confirmed | sealed "yes", "wait" or "no" |

Both show the same number: the first 8 bytes of BLAKE2b("Synapse pairing number" ‖ h ‖ Na ‖ Nb) as an integer, modulo 1,000,000.
**Both** people (or the same person at both screens) have to confirm it. Only then is the key of the partner stored.

Somebody in between has a different handshake with each side and so two different *h* and two different numbers. They cannot
look for matching ones, because Nb is fixed by C before Na is known, and Na is sent before Nb is. One attempt has a chance of one in
a million, and each further one needs the person to start again.

For a server, the person signs in to it in the browser as usual, opens the same window there and compares the number there.

### Sessions

`POST /api/sync/open` carries the first message of IK (`e, es, s, ss`) and is answered with the second (`e, ee, se` and a random
session id). The prologue is `synapse-sync-1 session`. A key that is not stored is refused with 403.
`POST /api/sync/box` with the header `X-Synapse-Session` then carries one question, and its answer comes back.

- **Direction and order:** each direction has its own key and counts its messages. The number is the nonce, so a message that is
  repeated, left out, swapped or sent back cannot be opened. A message that cannot be opened is refused and changes nothing, so junk from
  a stranger does not break a session.
- **Frames:** a message is cut into parts of at most 65,535 bytes as Noise demands. The first part contains the total length, so a message
  that was cut off is noticed.
- **Forward secrecy:** each session uses new temporary keys. Whoever steals the private key of a device later cannot read recorded sessions.
  There is one exception: the first message of a session. It contains nothing but the public key of the caller.
- **Replay:** the first message can be recorded and sent again. It opens a session whose key only the real caller could know. At most 32 such
  sessions are held, for 30 seconds each.
- **Any error** on the side of the caller ends the session, and a new one is opened. The rules above make repeating safe.
- Sessions end after 15 minutes without a message, when the partner is removed, and with the program.

### What it does not protect against

- **Pressing "yes" without looking.** The comparison is what stops somebody in between.
- **The partner itself.** A connected device gets all notes and may change all of them. If it is stolen or taken over, remove it in the
  settings of the others. What it already has stays there.
- **Whoever can use the computer.** Notes, database and keys are protected by the user account and disk encryption, nothing else.
- **What can be seen from outside:** who talks to whom and when, how much, and that it is Synapse. The names of the devices are encrypted, but whoever
  takes part in a pairing while it is open, on either side, gets to see the name and public key of the other device.
- **Being blocked.** Somebody in the network can prevent the exchange or disturb a pairing (it then fails with a message).
- **Quantum computers.** X25519 is not safe against them.

## Trust

- Partners for sync are a permission of their own. A browser, a paired phone or a key for MCP can neither call `/api/sync/*`
  (a login does not count there, only the key) nor see or change partners (`/api/peers*`, only for the person at the computer or
  signed in with the password).
- Requests to `/api/sync/*` with an `Origin` (from a web page) are refused. Without a session only 16 KB are read, and nothing but the
  handshake is looked at.

A partner is trusted with the notes, but its data is still checked like data from a stranger, as it could be damaged or
taken over:

- limits for the size of a page, a note, an attachment and for nesting
- uids are exactly 32 hex characters; paths go through the same check as those of the app, so nothing outside the vault or in
  hidden folders can be written; attachment names are plain names with a known type
- a time in the future is cut to the present, so that a wrong clock does not win for ever
- content is checked and stored as a document, never as HTML
- since each change keeps a version first, a device that sends nonsense can be removed and the notes restored

## Known limits

- A block that both devices *rewrote* is kept twice, but the history has only the versions that existed when an exchange happened or that History keeps
  anyway. Words that somebody typed and replaced within the same ten minutes are not in it, exactly as without sync.
- With three or more devices, a note that was changed on two of them before it ever was the same on both can end up as two notes. Nothing is lost.
- If the clock of a device is slow and somebody *undoes* a change there, the undo itself can be undone by another device. Text is not lost by it.
- A canvas that was renamed on one device and changed on the other is there under both names.
- The same sentence that was newly added on two devices at different places of a note is kept once.
- If the program is killed between writing the database and the Markdown file of a *new* note, the note is complete but can be in
  the top folder on that device, and moves there on the other one as well.
- A device cannot be called from outside a home network. Use Tailscale, or let both devices sync with a server.
- Both devices need a version of Synapse with the same protocol number.

## Tests

`backend/tests/test_sync.cpp`, run by `synapse_tests`; `synapse_tests --sync` runs more of the random ones (`SYNC_SEED`, `SYNC_RUNS`)
and one with 2,000 notes.

- Noise test vectors; changed, cut, repeated, swapped and misdirected messages; somebody in between while pairing
- two real servers with random edits, moves, deletions, reviews and exams on both sides, over a connection that breaks before or
  after a request was carried out, with restarts: both end up the same, every word that was exchanged is in a note or a version, and every word
  nobody removed is still in a note
- the same with canvases: cards added, moved, rewritten and deleted on both sides
- three devices in a triangle
- each case of the tables above, a restored backup, a copied vault, a database of an older version, attachments
- the same note in two windows, or open in one while it is deleted in the other
- a clock that is wrong, a partner that is removed during a round, one that sends broken things
- damaged and oversized input, wrong uids, paths with `..`; the fuzz target `sync` in `backend/tests/fuzz.cpp`
