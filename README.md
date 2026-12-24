<div align="center">

# Synapse

**Notion + Anki + Obsidian in one app. Local-first, open source, plain Markdown.**

Write notes with a block editor, turn any line into a flashcard, study with spaced repetition,
and watch a knowledge graph connect related notes by itself, using a small AI model that runs on your machine.

[![CI](https://github.com/moritzjh/Synapse/actions/workflows/ci.yml/badge.svg)](https://github.com/moritzjh/Synapse/actions/workflows/ci.yml)
[![Docker image](https://github.com/moritzjh/Synapse/actions/workflows/docker.yml/badge.svg)](https://github.com/moritzjh/Synapse/pkgs/container/synapse)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Website](https://moritzjh.github.io/Synapse/) · [Quick start](#quick-start) · [Features](#features) · [Comparison](#how-it-compares) · [AI / MCP](#ai-assistants-mcp) · [Deutsch](docs/README.de.md)

<img src="docs/screenshots/demo.gif" alt="Writing a flashcard in a note, studying it and exploring the graph" width="860">

</div>

## Why Synapse?

Students and lifelong learners usually juggle three apps: **Notion** to write, **Anki** to memorize
and **Obsidian** to connect ideas. Synapse does all three in one place:

- **Your notes are the flashcards.** Type `Question >> Answer` in a note and it becomes a card. No copying into another app.
- **Links appear by themselves.** Every note is embedded by a local model, so notes about the same topic are connected in the graph even if you never linked them.
- **Your data stays yours.** Everything lives in a folder of Markdown files that Obsidian (or any editor) can open. No account, no cloud, no telemetry.
- **Fast.** The backend is C++ (SQLite, HNSW vector index, ONNX Runtime). Search and embedding take milliseconds.

## Quick start

### Desktop app

Download the app for your system from the [latest release](https://github.com/moritzjh/Synapse/releases/latest):

| System | File |
|---|---|
| Windows 10/11 | `Synapse-Setup-<version>-windows-x64.exe` (installer) or `Synapse-<version>-windows-x64.zip` (portable) |
| macOS (Apple Silicon) | `Synapse-<version>-macos-arm64.dmg`. The app is not signed by Apple yet: on the first start, right-click it and choose **Open** |
| Linux | `synapse_<version>_amd64.deb` (`sudo apt install ./synapse_*.deb`) or `synapse-<version>-linux-x64.tar.gz` |

The app is native C++ and uses the web view of your system (WebView2, WebKit), with no Electron and no bundled browser.
Your notes are in `Documents/Synapse`. The first page offers an example, a PDF or an import to begin with. Choose another folder under **Settings → General**.
While it runs, MCP clients can connect to `http://127.0.0.1:47110/mcp`.

**Updates:** the app checks for new versions on start and shows a bar when one is out. One click downloads it, checks its
SHA-256 checksum and the signature of the release, installs it and restarts Synapse (Windows installer, macOS app, Linux `.deb` with your password).
Your notes and settings are kept. The check can be turned off under **Settings → Updates**.

**Backups:** your notes are plain files. What you learned, exams and chats are in a database that Synapse copies every day into its config folder
(the last week daily, the last month weekly). If the database gets damaged, the last good copy is put back at the next start; under
**Settings → General** you can also go back by hand. The copies are on the same computer, so keep one somewhere else, too.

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

Open **http://localhost:8080**. The first page offers an example, a PDF or an import to begin with
(set `SYNAPSE_DEMO=1` before the first start for a whole set of demo notes). Updating is `docker compose pull && docker compose up -d`; **Settings → Updates** can tell you when there is a new version.

### Phone and other devices

- **Desktop app:** Settings → Devices → allow access in the same network → *Connect device* shows a QR code. Scan it with
  your phone and your notes open there. Your computer has to be on. Every device has to be paired once and can be removed again.
- **On the go:** install [Tailscale](https://tailscale.com) on both devices and choose the Tailscale address for the QR code.
- **Own server:** set a password (Settings → Devices, or `SYNAPSE_PASSWORD`) **before** you change `127.0.0.1:8080:8080`
  to `8080:8080` or put it behind a domain. Outside your home network use HTTPS (reverse proxy or Tailscale).

**Without a connection:** a phone or tablet keeps a copy of the cards of the next 7 days (with images and formulas) and of your notes.
On the train you can study, read and capture thoughts; your ratings and thoughts are sent once Synapse can be reached again, and every
rating counts once, with the time you gave it. Editing notes, search and everything with AI wait for the connection. To *open* Synapse
without a connection, the phone has to reach it at an `https://` address (Tailscale as described [below](#sync-between-computers), or your own server) and have
opened it there once; add it to the home screen. Over plain `http://` it goes on working only as long as you leave it open. Turn it off,
or delete the copy, under **Settings → General**.

Traffic between a phone's browser and your computer is not encrypted inside your own network, so only turn this on in networks you trust.

### Sync between computers

Keep two computers, or a computer and your own server, up to date with each other. Each has all notes and works offline; changes are
exchanged when both can reach each other, without a cloud in between.

1. On one device: **Settings → Sync → Connect a computer or server → Wait for a connection**. It shows its address. With your own
   server, sign in to it in the browser and do this there.
2. On the other: enter that address (or `https://…` of your server).
3. Both show a number. If it is the same, confirm it on both, then bring the notes together. A backup is made first.

Notes, canvases, attachments (also PDFs), folders, exams and learning progress are synced; conversations in "Ask your notes" are not yet. If you changed a note on both devices,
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
<tr>
<td><img src="docs/screenshots/ai-chat.png" alt="AI chat beside the note: it added four flashcards to the note, with an undo button"></td>
<td><img src="docs/screenshots/ai-explain.png" alt="Studying: the AI explains why the answer is right"></td>
</tr>
</table>

**Notes (Notion-style editor)**
- Block editor with a `/` menu, a `⋮⋮` drag handle and "Turn into" for every block, plus Markdown shortcuts (`#`, `-`, `1.`, `[]`, `>`, ` ``` `)
- Headings, lists, to-dos, toggles, callouts, quotes, tables, images (paste or drop), [Mermaid](https://mermaid.js.org) diagrams
- **LaTeX** with `$…$` and `$$…$$` (KaTeX), click a formula to edit it with a live preview
- Code blocks with syntax highlighting and automatic language detection; pasted code lands in a code block
- **Databases** like Notion: table, board (kanban), calendar and chart views, properties (select, status, date, number…) and **formulas** (`if(prop("Done"), "✓", dateBetween(prop("Due"), now(), "days"))`)
- Folders, subfolders and subpages, folder pages, colours and emoji icons, clickable breadcrumbs
- `[[Wikilinks]]` with autocomplete, hover previews and backlinks. Mentions of other notes' titles are underlined with a one-click **"link it"** suggestion
- Every note is a `.md` file in the vault. Edit it in Obsidian or VS Code and Synapse picks it up. Raw Markdown mode built in

- **History:** every note keeps its earlier versions. See what changed since then, word by word, and bring one back; that can be undone too. Synapse also keeps the text from before an AI edit, a change in another app or a big deletion
- **Trash:** deleted notes and folders come back with their flashcards, learning progress and exams

**Flashcards (RemNote-style)**, written right in your notes:

| You write | You get |
|---|---|
| `Question >> Answer` | a front → back card |
| `Term :: Definition` | two cards, both directions |
| `Question >>` + a list below | a list card: items are revealed **one by one** |
| `The {{mitochondria}} are the …` | a cloze card, gaps revealed one by one |
| an image + "Cover" + drag boxes | **image occlusion**, boxes revealed step by step |

- Scheduling with **FSRS-5** (the algorithm of modern Anki), keys `Space` and `1`–`4`
- **Exams:** set a date and the notes it covers. New cards are spread over the days left and weak cards are pulled before the exam, with a predicted retention on exam day
- **Mock exams:** a timed test across all notes of an exam, with more questions where you are unsure. Answers are hidden until
  the end, then you compare, grade yourself (clear cases are graded for you) and see the result per note, weakest first. If you
  like, the result updates your study plan
- Study everything, one exam, one folder or a single note, right from the sidebar
- **Mix-up training:** Synapse finds cards that are similar in meaning but have different answers (mitosis / meiosis, arteries / veins, TCP / UDP) and shows them side by side, so you learn to tell them apart. Cards you mix up come back sooner
- **Explain mode** (Feynman technique): the note is hidden, you write what you remember, and the local model marks which passages you explained, which only partly and which are missing, with the key terms you left out

**Import**
- **Notion** (export as "Markdown & CSV", the zip as is): pages, subpages, images, links become wikilinks, databases become tables
- **Obsidian** vault folders, including `![[image]]` embeds, and any **Markdown** files
- **RemNote** Markdown exports: `<>`, `::`, `;;` and `>>>` become Synapse cards
- **PDF** (lecture slides, scripts): text with headings and lists becomes a note, the original PDF is attached. Scanned PDFs cannot become a note this way; add them on the page **Ask** and turn on text recognition to search and highlight them
- **Anki** decks (`.apkg` / `.colpkg`, old and new format): cloze, reversed cards, images and MathJax are kept, and **your learning progress** comes along (export with scheduling information)
- **Quizlet**, Excel and other lists: paste the text or drop a `.csv`, one card per line
- **Word** (`.docx`): headings, lists, tables, links, images and formulas
- Just drop files or a folder: Synapse finds out where they come from, shows what it found first, and an import can be undone

**Optional AI with your own key**, right where you work instead of in a separate chat:
- **Write the answer:** type `Question >>` and an **✦ Answer** button appears at the end of the line (or press `Ctrl+J`). The AI fills in the back of the card, using the note as context
- **Select text** for **✦ Explain** or **Change…**: shorter, simpler, as a list, as flashcards, or any instruction you type. The passage is rewritten in place
- **While studying:** **✦ Explain** under the revealed answer tells you *why* it is right, with an example and a memory hook
- **Chat beside the note:** it always knows the open note and your selection. Ask questions, or ask for changes ("add cards for the last section", "fix the formula"): the AI edits the note **live** and every change can be undone with one click. Starters: create flashcards, summarize, quiz me, explain simpler. Switch to *All notes* to ask across your vault
- In explain mode, the AI tells you what was wrong or missing in your explanation
- Off by default. Without a key there are no AI buttons at all; the local model (links, search, explain mode) never needs one
- Providers: OpenAI, Anthropic (Claude), Google Gemini, OpenRouter, Mistral, or a local model via Ollama / LM Studio (no key needed)
- **Your key stays safe:** it is stored encrypted (ChaCha20 + HMAC, with a machine key in `secret.key`, protected by Windows DPAPI on Windows), it is never shown again and never sent to the browser. Requests go from the Synapse backend to the provider you chose, only when you click an AI action

**Ask your notes and PDFs** (page **Ask** in the sidebar)
- Ask a question about everything, a folder, or just the notes and PDFs you pick. Synapse finds the passages that fit and opens them at the right place: in the note, or on the page of the PDF. This works without any AI, on your computer
- With your own AI key you get a written answer that uses only these passages, with numbered citations to click. It says so when your material does not contain the answer, and you can ask follow-up questions
- Only your question, the conversation and the passages found for it go to the provider you chose, never the whole vault. You see them before the first question is sent
- Save an answer as a note or turn it into flashcards; both keep the links to the sources

**Read PDFs, highlight, make cards**
- Click a link to a PDF in a note (or a source on the page **Ask**) to read it: contents, search, zoom, and it opens again where you stopped
- Select text and pick one of four colors, with a comment if you like. From a highlight you make a flashcard (question and answer, or cloze; with your own AI key you get a suggestion to edit) or insert it into a note as a quote. The link opens the PDF at exactly that place, and cards show their source while you study
- Your highlights are an ordinary note next to your others ("Script – Highlights"), readable in Obsidian or any editor. The PDF file itself is never changed. Highlights another PDF program has saved in the file can be taken over
- **Text recognition for scans and pictures** (Settings → Text in scans and pictures, optional 27 MB download): scanned pages and pictures in your notes become searchable, scanned pages can be highlighted like any other. It runs on your computer, page by page in the background, and can be paused. It reads printed text, not handwriting. On our [test pages](scripts/ocr-eval) (German and English, tilted, noisy, 120 to 300 dpi) 0.2 % of the characters were wrong; faint, noisy scans at low resolution are worse

<p align="center"><img src="docs/screenshots/ai-demo.gif" alt="The AI writes a card answer, explains a selected passage, adds flashcards to the note live and explains a card while studying" width="860"></p>

**Daily notes**
- **Today** in the sidebar opens the note of the day or creates it (`Journal/2026-12-21.md`, the same names as in Obsidian), with
  arrows to the previous and next one and a calendar for any other day. The folder can be changed in the settings

**Templates**
- Every note in the `Templates` folder is a template: insert it with `/`, pick it in a new note, or use it for all daily notes.
  `{{date}}`, `{{time}}` and `{{title}}` are filled in, also with a format as in Obsidian (`{{date:dddd, D MMMM}}`). Cards inside
  templates are never studied. A few examples can be added in the settings

**Second brain** (optional, Settings → Ways of working)
- Capture a thought or link in seconds with `Alt+N` (`⌃⌥N` on a Mac), the quick switcher or a button on the phone. It lands in an
  inbox, which you sort one by one with the keyboard: project, area, resource, archive or trash. Synapse suggests a place
  from notes with similar content, without any AI key
- Projects have a goal and, if you like, an end date. One page shows active projects, the inbox and your areas; a finished
  project moves to the archive in one step. Folders you already have can be assigned instead of moved
- Condense a note step by step: mark the best passages (`==like this==`, as in Obsidian), then the best of those, then write a
  short summary at the top, and show only the level you need

**AI wiki** (optional, needs an AI)
- Pick notes, folders and PDFs, and your AI proposes a wiki from them: pages about topics that link to each other, an index,
  open questions and contradictions, with a link to the source after every statement
- Before anything is sent you see which sources and how much text go to which provider, and about how many requests it takes.
  You can stop at any time and continue later
- Nothing is written until you accept it, page by page or all at once. When sources change, only the pages concerned are
  offered again, and what you wrote on a page yourself stays. Other AI tools can read the wiki [over MCP](#ai-assistants-mcp)

**Canvas**
- A free surface to arrange notes, text, images, PDFs, web links and groups, and to connect them with labelled arrows. Mouse,
  touch and keyboard, zoom, undo, and it stays quick with hundreds of cards
- Saved in the open [JSON Canvas](https://jsoncanvas.org) format (`.canvas` files in the vault), so Obsidian opens it too and
  the other way round. When you rename or move a note, its card follows

**Publish a note**
- **As a file:** one HTML file with images, formulas, diagrams and flashcards that fold out. It opens in any browser, on a
  phone and without internet
- **As a website:** the note and the linked notes you pick, as a ZIP file for any web host
- **As a link** on your own server with a password: others can read this one page without signing in, and nothing else. With a
  password and an end date if you like. Off until you switch it on; all links are listed under Settings → Shared pages
- Before anything leaves, Synapse shows what others will be able to read and what not

<details>
<summary>Put a website on GitHub Pages for free</summary>

1. Open the note, click **Publish** → **Website** → **Save ZIP** and unpack the file.
2. Create a new **public** repository on [github.com/new](https://github.com/new). Everybody can read what is in it.
3. Click **uploading an existing file** and drag the unpacked files (not the ZIP file or the folder) into the window, then **Commit changes**.
4. Under **Settings → Pages** choose the branch `main` and **Save**. After a minute or two the address of your page appears there.

To change the page, save it again and upload the new files the same way.
</details>

**Quick switcher**
- `Ctrl+K` (`⌘K` on a Mac, the magnifying glass on a phone) jumps to any note: type a few letters of the title, or words from the
  text. It also starts a new note, studying, the graph and everything else, all from the keyboard

**Knowledge graph (Obsidian-style)**
- Drawn like a map: one softly shaded region per folder or per topic (found by content, whatever folder a note is in), labels beside the notes, local graph around a note, filters, groups, time-lapse
- **Knowledge view:** switch the colours from folders to *how well you know each note right now* (solid, fading, nearly forgotten, not studied yet), computed from your review history. One click studies the weakest note
- **Time travel:** drag a slider to see that map on any day up to a year ahead, for example on exam day, either if you stop studying or with 15 or 30 minutes a day
- **Semantic edges:** a local embedding model ([multilingual-e5-small](https://huggingface.co/intfloat/multilingual-e5-small), 100+ languages) connects similar notes, with no API key and nothing leaving your machine. A more accurate model ([paraphrase-multilingual-mpnet-base-v2](https://huggingface.co/sentence-transformers/paraphrase-multilingual-mpnet-base-v2), 296 MB) can be downloaded in Settings → Linking notes; it finds about twice as many related notes with as few wrong ones (comparison: `scripts/model-eval/tune.py`). Notes are compared passage by passage and without what all of them have in common, such as their language. Your links help: what is similar to a note you linked counts as a little closer
- "Similar notes" next to every note: the percentage shows the two passages that match, and "does not fit" removes the pair from the list and the graph, on all your devices
- Search by meaning

**Yours**
- Local-first: a desktop app, one container or one binary, SQLite + a Markdown folder. Works offline
- **Sync** between computers or with your own server, directly and encrypted from end to end; changes to the same note are merged
- **Settings page:** switch between vaults (any folder, e.g. an existing Obsidian vault), new cards per day, desired retention
- English and German UI
- MIT licensed

## How it compares

| | Synapse | Notion | Obsidian | Anki | RemNote |
|---|:-:|:-:|:-:|:-:|:-:|
| Open source | ✅ MIT | ❌ | ❌ | ✅ AGPL | ❌ |
| Local-first, works offline | ✅ | ❌ | ✅ | ✅ | ⚠️ |
| Self-hosted, no account | ✅ | ❌ | ✅ | ✅ | ❌ |
| Notes are plain Markdown files | ✅ | ❌ | ✅ | ❌ | ❌ |
| Block editor (slash menu, drag & drop) | ✅ | ✅ | ⚠️ | ❌ | ✅ |
| Flashcards written inside notes | ✅ | ❌ | ⚠️ plugin | ❌ | ✅ |
| Spaced repetition (FSRS) | ✅ | ❌ | ⚠️ plugin | ✅ | ✅ |
| Image occlusion | ✅ | ❌ | ⚠️ plugin | ✅ | ✅ |
| Graph view | ✅ | ❌ | ✅ | ❌ | ⚠️ |
| Automatic links by meaning (local AI) | ✅ | ❌ | ⚠️ plugin | ❌ | ❌ |
| Forecast of what you will know on exam day, per topic | ✅ | ❌ | ❌ | ⚠️ workload only | ❌ |
| Finds cards you are likely to mix up | ✅ | ❌ | ❌ | ❌ | ❌ |
| Built-in MCP server for AI assistants | ✅ | ✅ | ⚠️ plugin | ⚠️ add-on | ❌ |
| Optional AI with your own key (or a local model) | ✅ | ❌ | ⚠️ plugin | ⚠️ add-on | ❌ |
| Desktop app | ✅ | ✅ | ✅ | ✅ | ✅ |
| Free | ✅ | freemium | ✅ (sync paid) | ✅ (iOS paid) | freemium |

✅ built in · ⚠️ partly / via plugins · ❌ no. This is our best understanding; corrections are welcome via issue or PR.

Synapse is younger and smaller than all of these. Your phone uses the notes of your computer or server
and can only study, read and capture without a connection to it, there is no app in the stores and no collaboration yet (see the [roadmap](#roadmap)). If you need those today, the apps above are great.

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

Tools: `list_notes`, `read_note`, `search_notes` (full-text + semantic),
`search_passages` (the exact passages in notes and PDFs), `create_note`, `update_note`, `delete_note`,
`list_tree`, `create_folder`, `move_note`, `get_databases`, `upsert_database_row`, `get_graph`, `list_cards`,
`review_queue`, `review_card`, `knowledge_status`, `list_exams`, `create_exam`, `update_exam`, `delete_exam`.

> *"Read my cell biology notes, write flashcards for everything important and create an exam for February 14th."*

## Configuration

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

Indexing a typical note takes ~4 ms, embedding a long note (~1400 tokens) ~45 ms on a laptop CPU. Tokenizer
and embeddings are verified against the Hugging Face reference implementation.

## Roadmap

- [x] Notes, wikilinks, backlinks, full-text search, graph
- [x] Local embeddings + automatic semantic links
- [x] Flashcards in notes, FSRS, image occlusion, exams
- [x] Markdown vault (Obsidian compatible), MCP server
- [x] Databases with formulas, folders, LaTeX, Anki import
- [x] Knowledge view: the graph coloured by how well you know each note
- [x] Explain mode: write a note from memory, see what you missed
- [x] Time travel: forecast of the knowledge map; mix-up training for similar cards
- [x] Mock exams: a timed test across all notes of an exam
- [x] Native desktop app for Windows, macOS and Linux
- [x] Settings page, vault switching, optional AI with your own key
- [x] Import from Notion, Obsidian, RemNote, Quizlet, Word, Excel, PDF and Markdown, Anki with learning progress
- [x] Phone layout, installable to the home screen
- [x] Connect a phone or second computer in the same network with a QR code
- [x] Password login for server installs
- [x] Security to the standard of an app that is already public: strict browser rules (CSP), automatic checks of the code and of all
  libraries, a way to report vulnerabilities, a review before every release
- [x] Phone: bar at the bottom, one thing per page, rarely used buttons behind "⋯"
- [x] AI: plain words and a way out when the credit is used up, a key for each provider, change over with one click
- [ ] Encrypted connection between phone and computer at home without extra software
- [ ] Several users on one server, each with their own notes
- [x] Sync between devices, end-to-end encrypted, directly from one to the other without a server, or through your own server
- [x] Offline use on the phone
- [ ] Dictation: speak instead of typing, recognised on your own computer (optional download)
- [x] Templates and daily notes, quick switcher, version history and trash, calendar and board views
- [x] Publishing a note as a page, canvas
- [x] PDF highlights → cards, OCR for scanned PDFs
- [x] Ask your notes and PDFs: answers with numbered sources that open the passage (NotebookLM-style)
- [x] Second brain mode: inbox, projects / areas / resources / archive, step-by-step summaries
- [x] AI wiki mode: the AI keeps a linked wiki up to date from your sources, for you and for other AI tools via MCP

## Security

Scripts in notes, imports and AI answers never run, uploaded files are only shown, and other devices need a password or have
to be paired. [SECURITY.md](SECURITY.md) says what is protected, what is not, and how to report a vulnerability in private.

## Contributing

Issues, ideas and pull requests are very welcome, including bug reports with a sample note. For larger changes please open an
issue first. The CI builds and tests the backend (`backend/build/synapse_tests`) and lints/builds the frontend.

**Releasing:** the git tag is the version. `git tag v0.3.0 && git push origin v0.3.0` builds the desktop packages and the
Docker image with that version and creates a draft release; publishing it makes the installed apps offer the update. Go through the
[release checklist](docs/RELEASE_CHECKLIST.md) first.

## License

[MIT](LICENSE). Bundled third-party code: [cpp-httplib](https://github.com/yhirose/cpp-httplib) (MIT),
[nlohmann/json](https://github.com/nlohmann/json) (MIT), [hnswlib](https://github.com/nmslib/hnswlib) (Apache-2.0),
[md4c](https://github.com/mity/md4c) (MIT), [Monocypher](https://monocypher.org) (BSD-2-Clause). ONNX Runtime (MIT) and the embedding model (MIT) are downloaded at build time.
The optional text recognition uses the PP-OCRv6 models of [PaddleOCR](https://github.com/PaddlePaddle/PaddleOCR) (Apache-2.0), downloaded on request.
