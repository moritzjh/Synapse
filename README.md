<div align="center">

# Synapse

**Notion + Anki + Obsidian in one app. Local-first, open source, plain Markdown.**

Write notes, turn any line into a flashcard and study it with spaced repetition,
while a small AI model on your own computer links the notes that belong together.

[![CI](https://github.com/moritzjh/Synapse/actions/workflows/ci.yml/badge.svg)](https://github.com/moritzjh/Synapse/actions/workflows/ci.yml)
[![Docker image](https://github.com/moritzjh/Synapse/actions/workflows/docker.yml/badge.svg)](https://github.com/moritzjh/Synapse/pkgs/container/synapse)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Website](https://moritzjh.github.io/Synapse/) · [Quick start](#quick-start) · [Features](#features) · [Comparison](#how-it-compares) · [AI / MCP](#ai-assistants-mcp) · [Deutsch](docs/README.de.md)

<img src="docs/screenshots/demo.gif" alt="Writing a flashcard in a note, studying it and exploring the graph" width="860">

</div>

## Why Synapse?

Many students write in **Notion**, memorize with **Anki** and connect ideas in **Obsidian**. Synapse does all three in one place:

- **Your notes are the flashcards.** Type `Question >> Answer` in a note and it is a card. No copying into another app.
- **Links appear by themselves.** A local model compares your notes, so those about the same topic are connected even if you never linked them.
- **Your data stays yours.** A folder of Markdown files that Obsidian or any editor can open. No account, no cloud, no telemetry.
- **It is ready for exam day.** Set a date, and new and weak cards are spread over the days you have left.

<p align="center">
<img src="docs/screenshots/phone-home.png" alt="Phone: the start page with today's cards and the next exam" width="240">
<img src="docs/screenshots/phone-note.png" alt="Phone: a note with a formula and flashcards" width="240">
<img src="docs/screenshots/phone-study.png" alt="Phone: rating a card" width="240">
</p>

## Quick start

### Desktop app

Download the app for your system from the [latest release](https://github.com/moritzjh/Synapse/releases/latest):

| System | File |
|---|---|
| Windows 10/11 | `Synapse-Setup-<version>-windows-x64.exe` (installer) or `Synapse-<version>-windows-x64.zip` (portable) |
| macOS (Apple Silicon) | `Synapse-<version>-macos-arm64.dmg` |
| Linux | `synapse_<version>_amd64.deb` (`sudo apt install ./synapse_*.deb`) or `synapse-<version>-linux-x64.tar.gz` |

The app is not signed by Apple or Microsoft yet, so the first start needs a confirmation. macOS: **System Settings → Privacy & Security →
Open Anyway** (before macOS 15: right-click → **Open**). Windows: **More info → Run anyway**.

It is native C++ and uses the web view of your system (WebView2, WebKit): no Electron, no bundled browser. Your notes are in
`Documents/Synapse`; choose another folder, for example an Obsidian vault, under **Settings → General**.

<details>
<summary>Updates and backups</summary>

**Updates:** the app looks for a new version at the start and every six hours, and shows a bar when one is out. One click downloads it, checks its
SHA-256 checksum and the signature of the release, installs it and restarts Synapse (Windows installer, macOS app, Linux `.deb` with your password).
Notes and settings are kept. You can turn the check off under **Settings → General**.

**Backups:** your notes are plain files. What you learned, exams and chats are in a database that Synapse copies every day into its config folder
(the last week daily, the last month weekly). If the database gets damaged, the last good copy is put back at the next start; under
**Settings → General** you can also go back by hand. The copies are on the same computer, so keep one somewhere else, too.
</details>

### Server (Docker)

For a home server or NAS. You need [Docker](https://www.docker.com/products/docker-desktop/). Then run **one** of these:

```bash
# Docker Compose (recommended): data ends up in ./synapse/data
mkdir synapse && cd synapse
curl -fsSLO https://raw.githubusercontent.com/moritzjh/Synapse/main/docker-compose.yml
docker compose up -d
```

```bash
# or a single docker run
docker run -d --name synapse -p 127.0.0.1:8080:8080 -v ./synapse-data:/data --restart unless-stopped ghcr.io/moritzjh/synapse:latest
```

Open **http://localhost:8080**. Set `SYNAPSE_DEMO=1` before the first start if you want a set of demo notes.
To update, run `docker compose pull && docker compose up -d`. The image is for x86-64 and ARM (64 bit).

<details>
<summary>Windows (PowerShell) without curl</summary>

```powershell
mkdir synapse; cd synapse
Invoke-WebRequest https://raw.githubusercontent.com/moritzjh/Synapse/main/docker-compose.yml -OutFile docker-compose.yml
docker compose up -d
```
</details>

<details>
<summary>Build from source instead</summary>

Requirements: CMake ≥ 3.20, a C++20 compiler, SQLite headers (`libsqlite3-dev` / `brew install sqlite`), Node.js ≥ 20.

```bash
git clone https://github.com/moritzjh/Synapse.git && cd Synapse
./scripts/setup_onnxruntime.sh                 # ONNX Runtime (Linux/macOS, x64/arm64)
./scripts/download_model.sh                    # multilingual-e5-small (or: minilm, English only)
cmake -S backend -B backend/build -G Ninja && cmake --build backend/build
(cd frontend && npm ci && npm run build)
cp -r demo/vault vault                         # optional demo notes
SYNAPSE_MODEL=models/multilingual-e5-small SYNAPSE_STATIC=frontend/dist ./backend/build/synapse synapse.db
```
For frontend development run `npm run dev` in `frontend/` (proxies `/api` to port 8080).
</details>

### Phone and other devices

- **Desktop app:** Settings → Devices → allow access in the same network → *Connect a device* shows a QR code. Scan it with
  your phone and your notes open there. Your computer has to be on. Every device has to be paired once and can be removed again.
- **On the go:** install [Tailscale](https://tailscale.com) on both devices and choose the Tailscale address for the QR code.
- **Own server:** set a password (Settings → Devices, or `SYNAPSE_PASSWORD`) **before** you change `127.0.0.1:8080:8080`
  to `8080:8080` or put it behind a domain. Outside your home network use HTTPS (reverse proxy or Tailscale).

Traffic between a phone's browser and your computer is not encrypted inside your own network, so only turn this on in networks you trust.

**Without a connection** you can still study the cards of the next 7 days, read your notes and capture thoughts. What you did is sent
once Synapse can be reached again.

<details>
<summary>How studying without a connection works</summary>

A phone or tablet keeps a copy of the cards of the next 7 days (with images and formulas) and of your notes. Every rating counts once, with
the time you gave it. Editing notes, search and everything with AI wait for the connection.

To *open* Synapse without a connection, the device has to reach it at an `https://` address (Tailscale as described [below](#sync-between-computers), or your own
server) and have opened it there once; add it to the home screen. Over plain `http://` it goes on working only as long as you leave it open.
Turn it off, or delete the copy, under **Settings → General**.
</details>

### Sync between computers

Keep two computers, or a computer and your own server, up to date with each other. Each has all notes and works offline; changes are
exchanged when both can reach each other, without a cloud in between.

1. On one device: **Settings → Devices → Connect a computer or server → Wait for a connection**. It shows its address. With your own
   server, sign in to it in the browser and do this there.
2. On the other: enter that address (or `https://…` of your server).
3. Both show a number. If it is the same, confirm it on both, then bring the notes together. A backup is made first.

Notes, canvases, attachments (also PDFs), folders, exams and learning progress are synced; conversations in *Ask your notes* are not yet.
If you changed a note on both devices,
the changes are merged. If it was the same paragraph, both versions stay and the note shows a box where you choose. The connection is always
encrypted from end to end, also over plain `http://` ([how it works](docs/SYNC_DESIGN.md)). With nginx in front of the server, allow
large requests: `client_max_body_size 30m`.

<details>
<summary>A real https:// address with Tailscale</summary>

Over the Tailscale address everything is already encrypted. With `tailscale serve` you also get an address like
`https://my-pc.tail1234.ts.net` with a certificate browsers accept, reachable only from your own devices:

```bash
tailscale serve --bg 47111   # desktop app, after "allow access in the same network" is on
tailscale serve --bg 8080    # own server (Docker), after a password is set
```

Tailscale prints the address. Open it on the other device and enter the pairing code or your password.
For the desktop app use port 47111, not 47110: that one is only for the computer itself. Do not use `tailscale funnel`,
it would put Synapse on the public internet.
</details>

## Features

<table>
<tr>
<td width="50%"><img src="docs/screenshots/note.png" alt="Note with flashcards and a formula"></td>
<td width="50%"><img src="docs/screenshots/study.png" alt="Studying a list card step by step"></td>
</tr>
<tr>
<td><img src="docs/screenshots/graph.png" alt="Knowledge graph with one shaded region per folder"></td>
<td><img src="docs/screenshots/timetravel.png" alt="Knowledge view with time travel: what you will still know in 90 days"></td>
</tr>
<tr>
<td><img src="docs/screenshots/mixups.png" alt="Mix-up training: two similar cards side by side"></td>
<td><img src="docs/screenshots/explain.png" alt="Explain mode: which passages of the note you explained from memory"></td>
</tr>
</table>

### Notes

- Block editor with a `/` menu, a `⋮⋮` handle to drag blocks, and Markdown shortcuts (`#`, `-`, `1.`, `[]`, `>`, ` ``` `)
- **LaTeX** with `$…$` and `$$…$$`, code with syntax highlighting, tables, toggles, callouts, images and [Mermaid](https://mermaid.js.org) diagrams
- **Databases** with table, board, calendar and chart views, and formulas
- `[[Wikilinks]]` with autocomplete, previews and backlinks. Where a note mentions the title of another one, one click links it
- Every note is a `.md` file. Edit it in Obsidian or VS Code and Synapse picks up the change

<details>
<summary>More: daily notes, templates, history, canvas, publishing, second brain</summary>

- **Folders** and subpages with colors and emoji icons
- **Daily notes:** *Today* in the sidebar opens the note of the day (`Journal/2026-12-21.md`, the same names as in Obsidian)
- **Templates:** every note in the `Templates` folder is one. Insert it with `/`; `{{date}}`, `{{time}}` and `{{title}}` are filled in, also with
  a format (`{{date:dddd, D MMMM}}`)
- **History and trash:** see what changed in a note, word by word, and bring an earlier version back. Deleted notes come back with their
  cards and learning progress
- **Quick switcher:** `Ctrl+K` (`⌘K` on a Mac) jumps to any note, creates one or runs a command
- **Canvas:** arrange notes, text, images, PDFs and links freely and connect them with arrows. Saved as [JSON Canvas](https://jsoncanvas.org),
  so Obsidian opens it too
- **Publish a note** (`⋯` → Publish) as one HTML file, as a small website (ZIP), or on your own server as a link, with a password and an end date
  if you like. You see beforehand what others can read
- **Second brain** (optional, Settings → Study and notes): capture thoughts with `Alt+N` (`⌃⌥N` on a Mac), sort them into projects, areas, resources
  and archive, and condense a note step by step
</details>

<details>
<summary>Put a published website on GitHub Pages for free</summary>

1. Open the note, click `⋯` → **Publish** → **Website** → **Save ZIP** and unpack the file.
2. Create a new **public** repository on [github.com/new](https://github.com/new). Everybody can read what is in it.
3. Click **uploading an existing file** and drag the unpacked files (not the ZIP file or the folder) into the window, then **Commit changes**.
4. Under **Settings → Pages** choose the branch `main` and **Save**. After a minute or two the address of your page appears there.

To change the page, save it again and upload the new files the same way.
</details>

### Flashcards and exams

Cards are written right in your notes:

| You write | You get |
|---|---|
| `Question >> Answer` | a front → back card |
| `Term :: Definition` | two cards, both directions |
| `Question >>` + a list below | a list card, revealed **one by one** |
| `The {{mitochondria}} are the …` | a cloze card, gaps revealed one by one |
| an image + "Hide areas" + drag boxes | **image occlusion**, revealed step by step |

- Scheduled with **FSRS-5** (modern Anki uses the same family of algorithms). Keys `Space` and `1`–`4`, on a phone also swipes
- **Exams:** set a date and the notes it covers. You see the recall to expect on exam day
- **Mock exams:** a timed test across all notes of an exam, with the result per note, weakest first
- **Mix-up training:** finds cards that are similar but have different answers (mitosis / meiosis, TCP / UDP) and shows them side by side
- **Explain mode:** the note is hidden, you write what you remember, and see which passages you explained and which are missing
- Study everything, one exam, one folder or a single note

### Knowledge graph

- A map with one shaded region per folder or topic. Notes with similar content are linked by a model on your computer, in many languages
- **Knowledge view:** the colors show how well you know each note right now
- **Time travel:** drag a slider to exam day to see what you will still know, if you stop studying or with 15 or 30 minutes a day
- Search by meaning, not only by words

<details>
<summary>About the model</summary>

Synapse uses [multilingual-e5-small](https://huggingface.co/intfloat/multilingual-e5-small). A more accurate model
([bekko-embedding-v1-a25m](https://huggingface.co/hotchpotch/bekko-embedding-v1-a25m), MIT, 234 MB) can be downloaded under Settings → AI and search → Linking
notes; in our test it finds about 40 % more related notes with no larger share of wrong ones (`scripts/model-eval/pairs.py`,
[how we measured](docs/research/similar3.md)).

Notes are compared passage by passage and without what all of them have in common, such as their language. The percentage beside a similar note
shows the two passages that match, and "does not fit" removes the pair, on all your devices.
</details>

### PDFs and questions to your notes

- Read PDFs, **highlight** in four colors, and turn a highlight into a flashcard or a quote. The link opens the PDF at exactly that place
- **Ask your notes:** ask about everything, a folder, or the notes and PDFs you pick. Synapse shows the passages that fit, without any AI.
  With your own AI key you get a written answer with numbered sources
- **Text recognition** (optional, 27 MB) makes scanned PDFs and images searchable, on your computer. Printed text only, no handwriting
  ([test pages and error rate](scripts/ocr-eval))

### Import

**Notion** · **Obsidian** · **Anki** with learning progress · **RemNote** · **Quizlet** · **Word** · **Excel** / CSV · **PDF** · Markdown.
Drop files or a folder: Synapse finds out what it is, shows what it found, and an import can be undone.

<details>
<summary>What is kept from which app</summary>

- **Notion** (export as "Markdown & CSV", the ZIP as it is): pages, subpages and images; links become wikilinks, databases become tables
- **Obsidian** vaults, including `![[image]]` embeds. You can also open the vault directly instead of importing it
- **Anki** (`.apkg` / `.colpkg`): cloze, reversed cards, images, MathJax and your **learning progress** (export with scheduling information). Audio is not taken over
- **RemNote:** the `.rem` export, or Markdown (`<>`, `::`, `;;` and `>>>` become cards)
- **Quizlet**, Excel and other lists: paste the text or drop a `.csv`, one card per line
- **Word** (`.docx`): headings, lists, tables, links, images and formulas
- **PDF:** text with headings and lists becomes a note, the original is attached. Add scanned PDFs under *Ask your notes* instead
</details>

### Optional AI with your own key

<p align="center"><img src="docs/screenshots/ai-demo.gif" alt="The AI writes a card answer, explains a selected passage, adds flashcards to the note live and explains a card while studying" width="860"></p>

- **✦ Answer** appears after `Question >>` (or `Ctrl+J`) and fills in the back of the card
- Select text for **✦ Explain** or **Change…**, and ask **✦ Explain** while studying why an answer is right
- The **chat beside the note** knows what you are looking at and can change the note live, with one click to undo
- **AI wiki:** your AI proposes linked pages from the notes and PDFs you pick, with a source after every statement. Only what you accept is written
- OpenAI, Anthropic (Claude), Google Gemini, OpenRouter, Mistral, or a local model with Ollama / LM Studio
- Off by default. Without a key there are no AI buttons, and everything else works

Your key is stored encrypted and never sent to the browser. Requests go from Synapse straight to the provider you chose, with the text in question;
the AI wiki and *Ask your notes* show you first what is sent. Details: [SECURITY.md](SECURITY.md).

## How it compares

| | Synapse | Notion | Obsidian | Anki | RemNote |
|---|:-:|:-:|:-:|:-:|:-:|
| Open source | ✅ MIT | ❌ | ❌ | ✅ AGPL | ❌ |
| Works offline | ✅ | ⚠️ chosen pages | ✅ | ✅ | ✅ |
| Self-hosted, no account | ✅ | ❌ | ✅ | ✅ | ❌ |
| Notes are plain Markdown files | ✅ | ❌ | ✅ | ❌ | ❌ |
| Block editor (slash menu, drag & drop) | ✅ | ✅ | ⚠️ | ❌ | ✅ |
| Flashcards written inside notes | ✅ | ❌ | ⚠️ plugin | ❌ | ✅ |
| Spaced repetition (FSRS) | ✅ | ❌ | ⚠️ plugin | ✅ | ✅ |
| Image occlusion | ✅ | ❌ | ⚠️ plugin | ✅ | ✅ |
| Graph view | ✅ | ❌ | ✅ | ❌ | ⚠️ |
| Automatic links by meaning (local AI) | ✅ | ❌ | ⚠️ plugin | ❌ | ❌ |
| Plans for an exam date | ✅ | ❌ | ❌ | ⚠️ by hand | ✅ |
| Forecast of what you will know on that day, per topic | ✅ | ❌ | ❌ | ⚠️ workload only | ❌ |
| Finds cards you are likely to mix up | ✅ | ❌ | ❌ | ❌ | ❌ |
| MCP server for AI assistants | ✅ | ✅ | ⚠️ plugin | ⚠️ add-on | ✅ |
| Optional AI with your own key (or a local model) | ✅ | ❌ | ⚠️ plugin | ⚠️ add-on | ❌ |
| Desktop app | ✅ | ✅ | ✅ | ✅ | ✅ |
| Phone app in the stores | ❌ browser | ✅ | ✅ | ✅ | ✅ |
| Working together with others | ❌ | ✅ | ⚠️ shared vaults | ❌ | ⚠️ shared knowledge bases |
| Free | ✅ | freemium | ✅ (sync paid) | ✅ (iOS paid) | freemium |

✅ built in · ⚠️ partly or via plugins · ❌ no. As of December 2026 and to the best of our knowledge; corrections are welcome as an issue or pull request.

Synapse is younger and smaller than all of these. A phone uses the notes of your computer or server; without a connection to it you can study, read
and capture, but not edit. If you need more than that today, the apps above are great.

## AI assistants (MCP)

Synapse includes a [Model Context Protocol](https://modelcontextprotocol.io) server, so Claude, Cursor and
other assistants can read and write your notes, create flashcards, quiz you and manage exams.

```bash
# Claude Code
claude mcp add --transport http synapse http://127.0.0.1:8080/mcp   # desktop app: port 47110
```

```json
// Claude Desktop (claude_desktop_config.json) – Docker install
{ "mcpServers": { "synapse": { "command": "docker", "args": ["exec", "-i", "synapse", "synapse", "mcp"] } } }
```

On a server with a password, create a key under **Settings → Devices** and send it as `Authorization: Bearer <key>`
(`synapse mcp` on the same machine needs no key; for another server set `SYNAPSE_TOKEN`).

<details>
<summary>All 21 tools</summary>

`list_notes`, `read_note`, `search_notes` (full-text + semantic),
`search_passages` (the exact passages in notes and PDFs), `create_note`, `update_note`, `delete_note`,
`list_tree`, `create_folder`, `move_note`, `get_databases`, `upsert_database_row`, `get_graph`, `list_cards`,
`review_queue`, `review_card`, `knowledge_status`, `list_exams`, `create_exam`, `update_exam`, `delete_exam`
</details>

> *"Read my cell biology notes, write flashcards for everything important and create an exam for February 14th."*

## Configuration

For the server, all optional.

<details>
<summary>Environment variables</summary>

| Variable | Default | Meaning |
|---|---|---|
| `PORT` | `8080` | HTTP port |
| `SYNAPSE_VAULT` | `vault` | Markdown folder (open it in Obsidian). If set, the vault can't be changed in the settings |
| `SYNAPSE_DB` | `<vault>/.synapse/synapse.db` | SQLite database (an existing `./synapse.db` is still used) |
| `SYNAPSE_CONFIG_DIR` | `~/.config/synapse`, `%APPDATA%\Synapse`, `~/Library/Application Support/Synapse` | where `settings.json` (vault, study and AI settings) and `secret.key` (encrypts the AI key) are kept. Without `secret.key` a saved AI key can no longer be read, enter it again |
| `SYNAPSE_MODEL` | – | embedding model folder; without it there are no semantic links |
| `SYNAPSE_HOST` | `127.0.0.1` | bind address. Set a password before you open it to others |
| `SYNAPSE_PASSWORD` | – | password for the whole server (at least 8 characters). Without it, one can be set under Settings → Devices |
| `SYNAPSE_LAN_PORT` | `47111` | port for paired devices in the same network (only open while turned on in the settings) |
| `SYNAPSE_ALLOWED_HOSTS` | – | extra host names the server answers to, e.g. `notes.example.com,192.168.1.20` (`*` = any). By default only `localhost` / `127.0.0.1`, which blocks other websites and DNS-rebinding from reaching your notes |
| `SYNAPSE_STATIC` | – | serve the built frontend |
| `SYNAPSE_DEMO` | `0` (Docker) | copy the demo notes on the very first start |
</details>

## Architecture

```
React 19 + TipTap ──HTTP/JSON──▶ C++20 backend (cpp-httplib)
                                 ├─ SQLite (WAL, FTS5): notes, links, cards, reviews, exams
                                 ├─ ONNX Runtime + own WordPiece/Unigram tokenizer → embeddings
                                 ├─ hnswlib HNSW index → similar notes / semantic edges
                                 ├─ FSRS-5 scheduler with exam deadlines
                                 ├─ Vault: two-way sync with Markdown files (md4c)
                                 └─ MCP server (Streamable HTTP + stdio bridge)
```

Measured with the small English model (all-MiniLM-L6-v2, 2 threads): full-text search about 1 ms, search by meaning about 3 ms, embedding a long note
(~1400 tokens) about 45 ms; larger models take longer. Tokenizer and embeddings are verified against the Hugging Face reference implementation.

## Roadmap

Next:

- [ ] Encrypted connection between phone and computer at home without extra software
- [ ] Several users on one server, each with their own notes
- [ ] Dictation: speak instead of typing, recognized on your own computer (optional download)

What is new in each version is listed in the [releases](https://github.com/moritzjh/Synapse/releases).

## Security

Scripts in notes, imports and AI answers never run, uploaded files are only shown, and other devices need a password or have
to be paired. [SECURITY.md](SECURITY.md) says what is protected, what is not, and how to report a vulnerability in private.

## Contributing

Issues, ideas and pull requests are very welcome, including bug reports with a sample note. For larger changes please open an
issue first. The CI builds and tests the backend (`backend/build/synapse_tests`) and lints/builds the frontend.

**Releasing:** the git tag is the version. `git tag v0.4.0 && git push origin v0.4.0` builds the desktop packages and the
Docker image with that version and creates a draft release; publishing it makes the installed apps offer the update. Go through the
[release checklist](docs/RELEASE_CHECKLIST.md) first.

## License

[MIT](LICENSE). Bundled third-party code: [cpp-httplib](https://github.com/yhirose/cpp-httplib) (MIT),
[nlohmann/json](https://github.com/nlohmann/json) (MIT), [hnswlib](https://github.com/nmslib/hnswlib) (Apache-2.0),
[md4c](https://github.com/mity/md4c) (MIT), [miniz](https://github.com/richgel999/miniz) (MIT), [Monocypher](https://monocypher.org) (BSD-2-Clause). ONNX Runtime (MIT) and the embedding model (MIT) are downloaded at build time.
The optional text recognition uses the PP-OCRv6 models of [PaddleOCR](https://github.com/PaddlePaddle/PaddleOCR) (Apache-2.0), downloaded on request.
