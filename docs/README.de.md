# Synapse

*English version: [README](../README.md)*

**Notizen, Karteikarten und Wissensgraph in einer App. Lokal, quelloffen, in normalem Markdown.**

<p align="center"><img src="screenshots/demo.gif" alt="Eine Karteikarte in einer Notiz schreiben, sie lernen und den Graphen ansehen" width="860"></p>

- **Deine Notizen sind die Karteikarten.** Tippe `Frage >> Antwort` in eine Notiz, schon ist es eine Karte.
- **Verknüpfungen entstehen von selbst.** Ein lokales KI-Modell erkennt, welche Notizen zusammengehören.
- **Deine Daten bleiben bei dir.** Ein Ordner mit Markdown-Dateien, den auch Obsidian öffnet. Kein Konto, keine Cloud, keine Telemetrie.
- **Rechtzeitig fertig zur Prüfung.** Trage das Datum ein, und Synapse verteilt die Karten auf die Tage bis dahin.

[Desktop-App](#desktop-app) · [Docker](#mit-docker-starten-server-z-b-nas) · [Aus dem Quellcode](#einrichtung-ohne-docker) · [KI-Assistenten (MCP)](#mcp-server) · [API](#api)

## Funktionen

### Notizen

- Block-Editor mit `/`-Menü, `⋮⋮` zum Verschieben und Markdown-Kürzeln (`#`, `-`, `[]`, `>` …)
- LaTeX-Formeln, Code mit Syntax-Highlighting, Tabellen, Callouts, aufklappbare Blöcke, Bilder und [Mermaid](https://mermaid.js.org)-Diagramme
- **Datenbanken** als Tabelle, Board, Kalender oder Grafik, mit Formeln
- `[[Links]]` mit Vorschlägen, Vorschau und Rückverweisen. `[[…]]`, `>>` und `{{…}}` siehst du nur, solange der Cursor darin steht
- Jede Notiz ist eine `.md`-Datei. Was du in Obsidian änderst, übernimmt Synapse nach wenigen Sekunden

<details>
<summary>Mehr: Ordner, Tagesnotizen, Vorlagen, Verlauf, Leinwand, Veröffentlichen, zweites Gehirn</summary>

- **Ordner und Unterseiten** mit Farbe und Emoji. Eine Unterseite ist wie in Obsidian `Zelle.md` + Ordner `Zelle/`
- **Tagesnotizen:** „Heute“ in der Seitenleiste öffnet die Notiz des Tages
- **Vorlagen:** Jede Notiz im Vorlagen-Ordner ist eine. Du fügst sie mit `/` ein; `{{date}}`, `{{time}}` und `{{title}}` werden ersetzt
- **Verlauf und Papierkorb:** frühere Fassungen Wort für Wort vergleichen und zurückholen. Gelöschte Notizen kommen mit Karten und Lernstand zurück
- **Schnellsuche:** `Strg+K` (`⌘K` am Mac) springt zu jeder Notiz und jedem Befehl
- **Leinwand:** Notizen, Text, Bilder, PDFs und Links frei anordnen und mit Pfeilen verbinden, im offenen Format [JSON Canvas](https://jsoncanvas.org)
- **Veröffentlichen** (`⋯` → Veröffentlichen): als eine HTML-Datei, als kleine Website (ZIP) oder auf dem eigenen Server als Link, auf Wunsch mit
  Passwort und Enddatum. Vorher siehst du, was andere lesen können
- **Zweites Gehirn** (freiwillig, Einstellungen → Lernen und Notizen): Gedanken mit `Alt+N` festhalten, nach Projekten, Bereichen, Ressourcen und
  Archiv sortieren und Notizen schrittweise verdichten
</details>

### Karteikarten und Prüfungen

| Du schreibst | Du bekommst |
|---|---|
| `Frage >> Antwort` | eine Karte mit Vorder- und Rückseite |
| `Begriff :: Definition` | zwei Karten, in beide Richtungen |
| `Frage >>` + Aufzählung darunter | eine Listen-Karte, die Punkte werden **einzeln aufgedeckt** |
| `Die {{Mitochondrien}} sind …` | einen Lückentext |
| Bild → „Abdecken“, Rechtecke ziehen | eine **Bild-Abdeckung**, Bereich für Bereich |

- Geplant mit **FSRS-5** (das moderne Anki nutzt dieselbe Familie von Verfahren). Tasten `Leertaste` und `1`–`4`, auf dem Handy auch Wischen
- **Prüfungen:** Neue Karten werden auf die Tage bis zur Prüfung verteilt, Wackeliges kommt vorher noch einmal dran. Du siehst, wie viel du am
  Prüfungstag voraussichtlich weißt
- **Probeprüfung:** Test auf Zeit über alle Notizen einer Prüfung, das Ergebnis pro Notiz, Schwächstes zuerst
- **Verwechslungen:** findet ähnliche Karten mit verschiedenen Antworten (Mitose/Meiose, Arterien/Venen) und zeigt sie nebeneinander
- **Erklär-Modus** (`⋯` → Erklären): Die Notiz wird verdeckt, du schreibst aus dem Kopf und siehst danach, was fehlt
- Lernen kannst du alles, eine Prüfung, einen Ordner oder eine einzelne Notiz

### Graph

- Eine Karte deiner Notizen nach Ordnern oder Themen, mit Verbindungen aus deinen Links und aus ähnlichem Inhalt
- **Wissen:** Die Farben zeigen, wie gut du jede Notiz gerade kannst
- **Zeitreise:** Ziehe den Regler auf den Prüfungstag und sieh, was dann noch sitzt, ohne Lernen oder mit 15 bzw. 30 Minuten am Tag

### PDFs und Fragen an deine Notizen

- PDFs lesen, in vier Farben **markieren** und aus Markierungen Karteikarten oder Zitate machen
- **Notizen fragen:** Synapse zeigt die passenden Stellen in Notizen und PDFs, auch ohne KI. Mit KI bekommst du eine Antwort mit nummerierten Quellen
- **Texterkennung** (freiwillig, 27 MB) macht eingescannte PDFs und Bilder durchsuchbar, auf deinem Computer. Nur gedruckter Text, keine Handschrift

### Importieren

**Notion** · **Obsidian** · **Anki** mit Lernstand · **RemNote** · **Quizlet** · **Word** · **Excel** / CSV · **PDF** · Markdown. Dateien oder einen Ordner
hineinziehen (in der Seitenleiste neben „Notizen“: `⋯` → Importieren): Synapse erkennt die Herkunft, zeigt vorher, was es gefunden hat, und ein Import lässt sich
rückgängig machen. Bei Notion „Markdown & CSV“ exportieren, bei Anki die Lernplanung einschließen.

### Handy und mehrere Computer

- **Handy:** Einstellungen → Geräte → Zugriff im selben Netzwerk erlauben → *Gerät verbinden* zeigt einen QR-Code. Dein Computer muss dafür an sein.
  Karten der nächsten 7 Tage und deine Notizen bleiben auch ohne Verbindung auf dem Handy
- **Mehrere Computer oder ein eigener Server** halten sich gegenseitig auf dem neuesten Stand, direkt und Ende-zu-Ende verschlüsselt
  (Einstellungen → Geräte → *Computer oder Server verbinden*, [so funktioniert es](SYNC_DESIGN.md))

### KI mit eigenem Schlüssel (freiwillig)

<p align="center"><img src="screenshots/ai-demo.gif" alt="Die KI schreibt eine Kartenantwort, erklärt eine markierte Stelle, ergänzt live Karteikarten in der Notiz und erklärt eine Karte beim Lernen" width="860"></p>

- **✦ Antwort** erscheint nach `Frage >>` (oder `Strg+J`) und füllt die Rückseite der Karte aus
- Text markieren für **✦ Erklären** oder **Ändern…**. Beim Lernen erklärt **✦ Erklären**, warum die Antwort stimmt
- Der **Chat neben der Notiz** kennt die offene Notiz und kann sie live ändern, mit einem Klick rückgängig
- **KI-Wiki:** Die KI schlägt aus deinen Notizen und PDFs verlinkte Seiten vor, mit einer Quelle hinter jeder Aussage. Geschrieben wird nur, was du annimmst
- OpenAI, Anthropic (Claude), Google Gemini, OpenRouter, Mistral oder ein lokales Modell mit Ollama / LM Studio
- Ohne Schlüssel gibt es keinen KI-Knopf, und alles andere funktioniert

Der Schlüssel wird verschlüsselt gespeichert und nie an den Browser geschickt. Mehr dazu: [SECURITY.md](../SECURITY.md) (englisch).

## Desktop-App

Die App für dein System gibt es beim [neuesten Release](https://github.com/moritzjh/Synapse/releases/latest):

| System | Datei |
|---|---|
| Windows 10/11 | `Synapse-Setup-<version>-windows-x64.exe` (Installer) oder `Synapse-<version>-windows-x64.zip` (portabel) |
| macOS (Apple Silicon) | `Synapse-<version>-macos-arm64.dmg` |
| Linux | `synapse_<version>_amd64.deb` (`sudo apt install ./synapse_*.deb`) oder `synapse-<version>-linux-x64.tar.gz` |

Die App ist noch nicht von Apple oder Microsoft signiert, der erste Start braucht deshalb eine Bestätigung. macOS: **Systemeinstellungen →
Datenschutz & Sicherheit → Dennoch öffnen** (vor macOS 15: Rechtsklick → **Öffnen**). Windows: **Weitere Informationen → Trotzdem ausführen**.

Die App ist natives C++ und nutzt die Web-Ansicht des Systems (WebView2 bzw. WebKit) – kein Electron, kein
mitgelieferter Browser. Deine Notizen liegen in `Dokumente/Synapse`, die Startseite bietet ein Beispiel, ein PDF oder einen Import an. Einen anderen Ordner
wählst du unter **Einstellungen → Allgemein**. MCP-Clients erreichen die laufende App unter `http://127.0.0.1:47110/mcp`.

**Updates:** Die App prüft beim Start, ob es eine neue Version gibt, und zeigt dann oben einen Hinweis. Ein Klick lädt
sie herunter, prüft die SHA-256-Prüfsumme und die Signatur, installiert sie und startet Synapse neu (Windows-Installer, macOS-App,
Linux-`.deb` mit deinem Passwort). Notizen und Einstellungen bleiben erhalten. Abschalten unter **Einstellungen → Allgemein**.

**Sicherungen:** Notizen sind normale Dateien. Lernfortschritt, Prüfungen und Chats liegen in einer Datenbank, die Synapse jeden Tag
in seinen Einstellungsordner kopiert. Ist sie beschädigt, wird beim nächsten Start die letzte gute Kopie zurückgeholt; von Hand geht das
unter **Einstellungen → Allgemein**. Die Kopien liegen auf demselben Computer, hebe also auch eine an einem anderen Ort auf.

## Mit Docker starten (Server, z. B. NAS)

Voraussetzung: [Docker Desktop](https://www.docker.com/products/docker-desktop/) (Windows/macOS) oder Docker Engine (Linux).

```bash
mkdir synapse && cd synapse
curl -fsSLO https://raw.githubusercontent.com/moritzjh/Synapse/main/docker-compose.yml
docker compose up -d
```

Das fertige Image (x86-64 und ARM) kommt von `ghcr.io/moritzjh/synapse`. Selbst bauen geht weiterhin mit
`git clone …` und `docker compose up -d --build`. Mit `SYNAPSE_DEMO=1` werden beim allerersten Start
Demo-Notizen angelegt.

Dann **http://localhost:8080** öffnen. Die Oberfläche gibt es auf Deutsch und Englisch (**Einstellungen → Allgemein**).

- **Deine Daten** liegen im Ordner `data/` neben der `docker-compose.yml`: `synapse.db` und `vault/` mit
  allen Notizen als `.md` – den Vault-Ordner kannst du direkt in Obsidian öffnen.
- **Stoppen / Starten:** `docker compose stop` · `docker compose start` – der Container startet mit dem PC
  automatisch mit (`restart: unless-stopped`), solange Docker läuft.
- **Update:** `docker compose pull && docker compose up -d`
- **Kleineres Modell** (nur Englisch, Image ≈ 360 MB): in `docker-compose.yml` `MODEL: minilm` setzen.
- **Linux:** `PUID`/`PGID` in `docker-compose.yml` auf die Ausgabe von `id -u`/`id -g` setzen, damit die
  Dateien in `data/` dir gehören.
- Der Port ist absichtlich nur an `127.0.0.1` gebunden. Bevor du ihn öffnest (`8080:8080` oder über eine Domain), setze ein
  Passwort: **Einstellungen → Geräte** oder `SYNAPSE_PASSWORD`. Außerhalb des Heimnetzes nur mit HTTPS (Reverse Proxy, Tailscale).
  Mit Tailscale geht das ohne eigenes Zertifikat: `tailscale serve --bg 8080` (Desktop-App: `47111`, danach das Gerät koppeln).
- **Mit einem Computer synchronisieren:** Melde dich im Browser am Server an, öffne dort **Einstellungen → Geräte → Computer oder Server
  verbinden → Auf Verbindung warten** und gib die Adresse des Servers am Computer ein. Vergleiche die Zahl auf beiden Bildschirmen, fertig.
- Sicherheitslücke gefunden? Bitte nicht als Issue, sondern vertraulich melden: [SECURITY.md](../SECURITY.md).

**MCP mit Docker:** per HTTP an `http://localhost:8080/mcp`, oder über stdio, z. B. für Claude Desktop:

```json
{ "mcpServers": { "synapse": { "command": "docker", "args": ["exec", "-i", "synapse", "synapse", "mcp"] } } }
```

## Einrichtung (ohne Docker)

Voraussetzungen: CMake ≥ 3.20, ein C++20-Compiler, SQLite3-Header (`libsqlite3-dev` / `brew install sqlite`),
Node.js ≥ 20.

```bash
# 1. ONNX Runtime holen (Linux/macOS, x64/arm64)
./scripts/setup_onnxruntime.sh

# 2. Embedding-Modell laden
./scripts/download_model.sh          # multilingual-e5-small – Deutsch, Englisch, … (empfohlen)
./scripts/download_model.sh minilm   # all-MiniLM-L6-v2 – kleiner, nur Englisch

# 3. Backend bauen + testen
cd backend
cmake -S . -B build -G Ninja && cmake --build build
./build/synapse_tests

# 4. Backend starten (Port 8080)
SYNAPSE_MODEL=../models/multilingual-e5-small ./build/synapse synapse.db

# 5. Frontend (Dev-Server mit Proxy auf :8080)
cd ../frontend && npm install && npm run dev
```

Production: `npm run build`, dann `SYNAPSE_STATIC=../frontend/dist ./build/synapse` – das Backend liefert
das Frontend selbst aus.

| Umgebungsvariable | Bedeutung                                                       |
|-------------------|-----------------------------------------------------------------|
| `PORT`            | HTTP-Port (Standard 8080)                                       |
| `SYNAPSE_MODEL`   | Modellordner (`model.onnx`, `tokenizer.json`, `synapse.json`); ohne → keine Auto-Links |
| `SYNAPSE_VAULT`   | Markdown-Ordner (Standard `vault`); wenn gesetzt, lässt er sich in den Einstellungen nicht ändern |
| `SYNAPSE_DB`      | SQLite-Datenbank (Standard `<vault>/.synapse/synapse.db`, ein vorhandenes `./synapse.db` wird weiter genutzt) |
| `SYNAPSE_CONFIG_DIR` | Ort der `settings.json` (Vault, Lern- und KI-Einstellungen) und von `secret.key` (verschlüsselt den KI-Schlüssel; ohne ihn muss der Schlüssel neu eingegeben werden); Standard `~/.config/synapse`, `%APPDATA%\Synapse` bzw. `~/Library/Application Support/Synapse` |
| `SYNAPSE_HOST`    | Bind-Adresse (Standard `127.0.0.1`, nur lokal erreichbar)       |
| `SYNAPSE_PASSWORD` | Passwort für den ganzen Server (mindestens 8 Zeichen); sonst unter Einstellungen → Geräte |
| `SYNAPSE_LAN_PORT` | Port für gekoppelte Geräte im selben Netz (Standard `47111`, nur offen, wenn eingeschaltet) |
| `SYNAPSE_ALLOWED_HOSTS` | weitere Hostnamen, unter denen der Server antwortet (z. B. `notizen.example.com`, `*` = alle); Standard: nur `localhost` |
| `SYNAPSE_STATIC`  | gebautes Frontend ausliefern                                    |

`synapse.json` im Modellordner: `prefix`/`query_prefix` (für e5: `"passage: "`/`"query: "`),
`max_tokens`, `max_windows`, `link_threshold` (ab welcher Kosinus-Ähnlichkeit eine Kante entsteht) und `centred_threshold` (für Modelle wie e5, bei denen
alle Texte einander ähnlich sehen: Notizen werden dann ohne diesen gemeinsamen Anteil verglichen, ab diesem Wert).

**Genaueres Modell:** Unter Einstellungen → KI und Suche → „Notizen verknüpfen“ lässt sich
[bekko-embedding-v1-a25m](https://huggingface.co/hotchpotch/bekko-embedding-v1-a25m) (MIT, 234 MB) herunterladen. Es findet in
unserem Test rund 40 % mehr zusammengehörige Notizen, ohne dass der Anteil der falschen steigt. Wer das frühere Modell
paraphrase-multilingual-mpnet-base-v2 geladen hat, kann es weiter benutzen. Der Download ist auf eine feste
Revision festgelegt und wird per SHA-256 geprüft; er landet im Einstellungsordner unter `models/`. Der Vergleich der Modelle
liegt in `scripts/model-eval` (GitHub Action „Model eval“).

## Der Notizordner

- Dateiname = Titel, Bilder liegen in `attachments/`, gelöschte Notizen in `.trash/`
- Änderungen von außen liest Synapse alle 2 Sekunden ein, eigene schreibt es sofort
- `synapse-id` im Front-Matter sorgt dafür, dass eine umbenannte oder verschobene Notiz ihren Lernstand behält. Andere Felder bleiben unangetastet
- Fehlen plötzlich alle Dateien (z. B. ein nicht eingehängtes Laufwerk), wird nichts gelöscht

## Markdown-Format der Spezialblöcke

Alles bleibt in Obsidian lesbar; Synapse-Daten, die Markdown nicht abbilden kann, stehen in HTML-Kommentaren
(in Obsidians Leseansicht unsichtbar):

| Block            | In der `.md`-Datei                                                     |
|------------------|------------------------------------------------------------------------|
| Callout / Toggle | `> [!tip]` / `> [!toggle]- Titel`                                     |
| Unterseite       | `[[Titel]]`                                                            |
| Datenbank        | `<!-- synapse-db {…} -->` + lesbare Tabelle (Änderungen gehen über Synapse oder MCP) |
| Bild-Abdeckung   | `![alt](attachments/…)` + `<!-- synapse-occlusion […] -->`              |

## MCP-Server

Der Backend-Prozess spricht das [Model Context Protocol](https://modelcontextprotocol.io) – über HTTP unter
`http://127.0.0.1:8080/mcp` und über stdio mit `synapse mcp` (leitet an das laufende Backend weiter).

**Claude Code**
```bash
claude mcp add --transport http synapse http://127.0.0.1:8080/mcp
```

**Claude Desktop** (`claude_desktop_config.json`)
```json
{
  "mcpServers": {
    "synapse": { "command": "/pfad/zu/synapse/backend/build/synapse", "args": ["mcp"] }
  }
}
```

| Tool            | Zweck                                                                  |
|-----------------|------------------------------------------------------------------------|
| `list_notes`    | alle Notizen                                                           |
| `read_note`     | Notiz als Markdown + Backlinks + ähnliche Notizen (per id oder Titel)  |
| `search_notes`  | Volltext- und/oder semantische Suche                                   |
| `search_passages` | die passenden Stellen in Notizen und PDFs (mit Abschnitt bzw. Seite) |
| `create_note`   | Notiz aus Markdown anlegen (inkl. Karteikarten-Syntax)                 |
| `update_note`   | ersetzen, anhängen, umbenennen                                         |
| `delete_note`   | löschen (Datei → `.trash`)                                             |
| `list_tree` / `create_folder` / `move_note` | Ordner und Hierarchie                       |
| `get_databases` / `upsert_database_row` | Datenbanken lesen, Zeilen anlegen/ändern (z. B. Aufgaben) |
| `get_graph`     | Wissensgraph mit Link- und Ähnlichkeitskanten                          |
| `list_cards`    | Karteikarten einer Notiz                                               |
| `review_queue`  | fällige Karten (optional pro Prüfung) – z. B. um dich abzufragen       |
| `review_card`   | Bewertung 1–4 eintragen                                                |
| `knowledge_status` | wie gut jede Notiz gerade sitzt                                       |
| `list_exams` / `create_exam` / `update_exam` / `delete_exam` | Prüfungen verwalten       |

Beispiel: *„Lies meine Notizen zur Zellbiologie, erstelle Karteikarten für alles Wichtige und lege eine Prüfung
für den 14. Februar an.“*

## Architektur

```
React (TipTap-JSON) ──HTTP/JSON──▶ C++ Backend ◀── MCP (HTTP /mcp, stdio) ── Claude & Co.
                                    ├─ Service       gemeinsame Logik für REST und MCP
                                    ├─ NoteStore     SQLite: notes, wikilinks, cards, review_log, exams, embeddings
                                    ├─ Vault         .md-Dateien ⇄ Notizen (md4c-Parser, Polling, Rename-Erkennung)
                                    │                content.cpp: JSON → Text, Karten-Erkennung
                                    ├─ SemanticIndex Hintergrund-Thread, entprellt (1,5 s nach letzter Änderung)
                                    │   ├─ Tokenizer  WordPiece + Unigram aus tokenizer.json (eigene Impl.)
                                    │   ├─ Embedder   ONNX Runtime, Mean-Pooling, L2-Norm
                                    │   └─ HNSW       hnswlib, Kosinus über Inner Product
                                    └─ FSRS-5        Scheduler für Karteikarten, prüfungsbewusst
```

Gemessen (all-MiniLM-L6-v2, 2 Threads): Volltextsuche ≈ 0,8 ms, semantische Suche inkl. Einbetten der
Anfrage ≈ 3,4 ms, Einbetten einer langen Notiz (~1400 Tokens) ≈ 45 ms. C++-Tokenizer und Embeddings sind
gegen die HuggingFace-Referenz geprüft (identische Token-IDs, identische Kosinuswerte).

## API

<details>
<summary>Die wichtigsten Adressen</summary>

| Methode | Pfad                         | Zweck                                       |
|---------|------------------------------|---------------------------------------------|
| GET     | `/api/notes`                 | Alle Notizen (ohne Inhalt)                  |
| GET/PUT/DELETE | `/api/notes/:id`      | Notiz lesen / speichern / löschen           |
| POST    | `/api/notes`                 | `{title, content}` anlegen (content = TipTap-JSON oder Text) |
| GET     | `/api/notes/:id/backlinks`   | Notizen, die hierher verlinken              |
| GET     | `/api/notes/:id/similar`     | semantisch ähnliche Notizen, ohne schon verlinkte |
| GET     | `/api/notes/:id/similar/:other/why` | die beiden Abschnitte, die sich am ähnlichsten sind |
| GET     | `/api/notes/:id/unlike`      | als „passt nicht“ markierte Notizen         |
| PUT, DELETE | `/api/notes/:id/unlike/:other` | Paar als „passt nicht“ markieren, zurücknehmen |
| GET     | `/api/notes/:id/cards`       | Karteikarten dieser Notiz                   |
| GET     | `/api/search?q=`             | Volltextsuche                               |
| GET     | `/api/semantic-search?q=`    | Suche nach Bedeutung                        |
| GET     | `/api/graph`                 | Knoten + Kanten (`link` / `semantic`)       |
| GET     | `/api/review/queue`          | fällige + neue Karten inkl. Intervall-Vorschau |
| GET     | `/api/review/stats`          | fällig / neu / heute gelernt                |
| POST    | `/api/cards/:id/review`      | `{rating: 1..4}`                            |
| POST    | `/api/uploads`               | Bild-Upload (multipart `file`)              |
| GET/POST/PUT/DELETE | `/api/exams[/:id]` | Prüfungen inkl. Fortschritt                 |
| GET     | `/api/review/queue?exam=`    | Lern-Warteschlange einer Prüfung            |
| GET     | `/api/review/queue?path=`    | nur Karten eines Ordners (`Uni/Bio`) oder einer Notiz (`Uni/Bio/Zelle.md`, inkl. Unterseiten); gilt auch für `/stats` |
| GET     | `/api/tree`                  | Ordner, Notizen mit Pfad, `folder_meta` (Farbe/Emoji) |
| GET     | `/api/mastery?at=&study=`    | Wissensstand pro Notiz, optional als Vorhersage für einen Zeitpunkt (`at` in ms) bei `study` Minuten Lernen pro Tag |
| GET     | `/api/confusables`           | Kartenpaare mit Verwechslungsgefahr (`?path=` / `?exam=` wie bei der Lern-Warteschlange) |
| POST    | `/api/notes/:id/explain`     | `{text}` – Erklär-Modus: Abdeckung pro Abschnitt |
| PUT     | `/api/folders/meta`          | `{path, color, icon}` – Ordnerfarbe/-emoji (leer = entfernen) |
| POST    | `/api/ask/search`            | `{question, scope?, limit?}` – passende Stellen in Notizen und PDFs |
| GET     | `/api/ask/sources`           | PDFs im Vault und ob ihr Text lesbar ist    |
| GET/POST/PUT/DELETE | `/api/ask/chats[/:id]` | gespeicherte Unterhaltungen             |
| GET     | `/api/status`                | Modell, Anzahl indexierter Notizen, Vault   |
| POST    | `/mcp`                       | MCP (JSON-RPC)                              |
</details>

Was noch geplant ist, steht in der [englischen README](../README.md#roadmap).
