# Synapse

*English version: [README](../README.md)*

Notizen + Karteikarten + Wissensgraph – RemNote-artig (Notion + Anki), mit einem Graphen wie in
Obsidian. Ähnliche Inhalte werden von einem **lokalen KI-Modell** automatisch verknüpft.

- **Backend:** C++20 · cpp-httplib · SQLite (WAL + FTS5) · ONNX Runtime · hnswlib (HNSW-Vektorindex) · FSRS-5 · md4c · MCP
- **Frontend:** React 19 · TypeScript · Vite · TipTap (ProseMirror) · Mermaid · react-force-graph

## Features

**Ordner & Unterseiten**
- Ordner und Unterordner in der Seitenleiste (Drag & Drop, Rechtsklick-Menü, Umbenennen, Löschen → `.trash`);
  Notizen lassen sich dort ebenfalls löschen
- Klick auf einen Ordner öffnet ihn als Seite: Unterordner als Kacheln, Notizen als Liste, Anzahl Karten, „Lernen“
- Ordner bekommen eine **Farbe** und/oder ein **Emoji** (Klick auf das Ordnersymbol oder Rechtsklick → „Farbe & Symbol“)
- Klickbarer **Pfad** über jeder Notiz und jedem Ordner (`Notizen › Uni › Bio`)
- Unterseiten wie in Notion: `Zelle.md` + Ordner `Zelle/` (Obsidian-Folder-Note-Konvention)
- `/Unterseite` legt eine Kindseite an und fügt einen Seiten-Block ein

**Notizen (Notion-Stil)**
- Fett, kursiv, unterstrichen, durchgestrichen, Markieren, Inline-Code, Überschriften
- Listen, To-dos, Zitate, Trennlinien, Tabellen (Zeilen/Spalten hinzufügen, Breite ziehen)
- Codeblöcke mit Syntax-Highlighting (Python, JS/TS, C/C++, Java, Rust, Go, SQL, …): Sprache wird automatisch
  erkannt oder oben im Block gewählt, Tab rückt ein, „Kopieren“-Knopf. Eingefügter Code (aus IDE, Terminal, …)
  landet automatisch in einem Codeblock statt als lose Absätze
- Neue Notizen starten ohne Titel („Ohne Titel“ ist nur der Platzhalter), der Cursor steht direkt im Titel
- Bilder: Button, Einfügen aus der Zwischenablage oder Drag & Drop (Upload ins Backend)
- Diagramme/Grafiken mit [Mermaid](https://mermaid.js.org) (Flowchart, Sequenz, Mindmap, Pie, Gantt …)
- Callouts (`> [!tip]` in Obsidian) und aufklappbare Toggles
- **Datenbanken** (`/Datenbank`, `/Task-Tracker`): Eigenschaften vom Typ Text, Zahl, Auswahl, Mehrfachauswahl,
  Status, Datum, Checkbox, Link und **Formel**; Ansichten **Tabelle**, **Board** (Kanban, Drag & Drop) und
  **Diagramm** (Balken, Linie, Ring); Filter, Sortierung, Summenzeile
- Formeln wie in Notion: `prop("Preis") * prop("Menge")`, `if(prop("Status") == "Erledigt", "✓", dateBetween(prop("Fällig"), today(), "days"))`
  – Operatoren `+ - * / % == != < > and or not`, Funktionen u. a. `if concat length contains round min max sum now today dateAdd dateBetween formatDate empty`
- **Blöcke wie in Notion**: beim Darüberfahren erscheinen links `+` (Block darunter einfügen) und `⋮⋮`
  (ziehen = verschieben, klicken = Menü mit „Umwandeln in“, Als Karteikarte, Duplizieren, Nach oben/unten, Löschen);
  Backspace am Anfang einer Überschrift, eines Listenpunkts oder Zitats macht daraus wieder normalen Text
- `/` öffnet das gruppierte Befehlsmenü (mit Markdown-Kürzeln wie `#`, `-`, `[]`), `[[` vervollständigt Links
- Formatierung über ein Menü, das bei Textauswahl erscheint (inkl. Blocktyp umwandeln, „Lücke“ und „Karte“)
- **Live-Preview** wie in Obsidian: `[[…]]`, `>>`, `::` und `{{…}}` werden nur angezeigt, solange der Cursor darin steht;
  sonst Link-Text, Karten-Pille bzw. markierte Lücke. Links öffnen per Klick, Vorschau beim Darüberfahren,
  nicht existierende Ziele sind gestrichelt
- **Markdown-Quelltext** (`</>` oben rechts): die rohe `.md`-Datei direkt bearbeiten

**Leinwand**
- Notizen, Text, Bilder, PDFs, Weblinks und Gruppen frei anordnen und mit beschrifteten Pfeilen verbinden
- Offenes Format [JSON Canvas](https://jsoncanvas.org) (`.canvas`-Dateien im Vault), auch in Obsidian zu öffnen

**Notiz veröffentlichen** (Knopf über der Notiz)
- Als einzelne HTML-Datei, als kleine Website (ZIP, z. B. für GitHub Pages) oder auf dem eigenen Server mit Passwort
  als Link, auf Wunsch mit eigenem Passwort und Enddatum. Vorher siehst du, was andere lesen können und was nicht

**Verknüpfung**
- `[[Notiz]]`-Links + Backlinks, Volltextsuche (FTS5, BM25)
- Jede Notiz wird lokal eingebettet (Embedding); per HNSW-Index werden ähnliche Notizen gefunden und als
  feine Kanten (je ähnlicher, desto kräftiger) in den Graphen eingetragen – ohne dass du etwas verlinken musst
- **Graph**: Farben nach Ordner oder Thema (validierte, farbenblind-taugliche Palette), Beschriftungen ohne Überlappung,
  Hover hebt Nachbarn hervor, Suche, Filter (Links / Unterseiten / Ähnlichkeit mit Schwellwert / Waisen / Ordner
  per Legende), **lokaler Graph** um eine Notiz mit 1–4 Schritten, einstellbare Kräfte und Knotengröße
- „Ähnliche Notizen“-Leiste neben dem Editor, semantische Suche (`/api/semantic-search`)

**Karteikarten (RemNote-Stil)** – entstehen direkt aus dem Notiztext:

| Schreibweise                         | Karte                                                  |
|--------------------------------------|--------------------------------------------------------|
| `Frage >> Antwort`                   | Vorderseite → Rückseite (`Frage>>` reicht, die Leerzeichen kommen automatisch) |
| `Begriff :: Definition`              | zwei Karten (vorwärts + rückwärts)                     |
| `Frage >>` + Aufzählung darunter     | Listen-Karte: Punkte werden **einzeln aufgedeckt**. Enter nach `Frage >>` startet die Aufzählung direkt; in einer Aufzählung wird daraus eine eingerückte Unterliste |
| `Die {{Mitochondrien}} sind …`       | Lückentext: jede Lücke ist **abgedeckt** und einzeln aufdeckbar |
| Bild → „Abdecken“, Rechtecke ziehen  | **Bild-Abdeckung**: Bereiche werden schrittweise aufgedeckt (optional mit Antwort-Text) |

Gelernt wird mit dem FSRS-5-Algorithmus (wie im modernen Anki): Nochmal / Schwer / Gut / Einfach, Tasten
`Leertaste` (aufdecken) und `1`–`4`. 20 neue Karten pro Tag. Lange Karten scrollen innerhalb der Karte.

**Wissensstand und Zeitreise**: Im Graph färbt der Schalter „Wissen“ jede Notiz danach, wie gut du ihre Karten
gerade kannst. Mit dem Zeitregler siehst du dieselbe Karte für einen späteren Tag, z. B. den Prüfungstag – ohne Lernen
oder bei 15 bzw. 30 Minuten am Tag.

**Verwechslungs-Training** („Verwechslungen“ oben in der Lernansicht): Synapse findet Karten, die sich inhaltlich
ähneln, aber verschiedene Antworten haben (Mitose/Meiose, Arterien/Venen), und zeigt sie nebeneinander. Verwechselte
Karten kommen früher wieder.

**Erklär-Modus** („Erklären“ oben in der Notiz): Die Notiz wird verdeckt, du schreibst aus dem Kopf, und Synapse zeigt
pro Abschnitt „Erklärt“, „Teilweise“ oder „Fehlt“ samt der nicht erwähnten Begriffe.

**Gezielt lernen**: Jede Notiz und jeder Ordner hat in der Seitenleiste einen kleinen Karten-Knopf (beim
Darüberfahren), Notizen mit Karten zusätzlich „Lernen“ oben rechts, Ordner-Seiten einen „Lernen“-Knopf. Gelernt
werden dann nur die Karten dieser Notiz (inkl. Unterseiten) bzw. dieses Ordners (inkl. Unterordner) – fällige
Wiederholungen und alle neuen Karten des Bereichs.

**Prüfungen** – trage ein, wann du welche Notizen können musst:
- Neue Karten dieser Notizen werden gleichmäßig auf die Tage bis zur Prüfung verteilt (fertig spätestens am Vortag).
- Würde eine Karte erst nach der Prüfung wieder drankommen und wäre die erwartete Erinnerung am Prüfungstag
  < 95 %, wird sie auf den Vortag vorgezogen. Sichere Karten bleiben, wo sie sind.
- Die Übersicht zeigt pro Prüfung die **erwartete Erinnerung am Prüfungstag**, sichere Karten, heutige neue Karten.
- „Lernen“ lässt sich auf eine Prüfung einschränken.

**Markdown-Vault (Obsidian-kompatibel)** – jede Notiz liegt zusätzlich als `.md`-Datei in `vault/`:
- Öffne den Ordner einfach in Obsidian. Änderungen dort (oder in jedem anderen Editor) werden alle 2 s eingelesen,
  Änderungen in Synapse sofort geschrieben.
- Dateiname = Titel, Unterordner bleiben erhalten, Bilder liegen in `vault/attachments/`.
- `synapse-id` im Front-Matter sorgt dafür, dass Umbenennen/Verschieben die Notiz (und ihre Lernhistorie) behält;
  andere Front-Matter-Felder (tags, aliases …) bleiben unangetastet.
- Gelöschte Notizen landen in `vault/.trash/`. Fehlt plötzlich mehr als die Hälfte aller Dateien (z. B. Laufwerk nicht
  eingehängt), wird nichts gelöscht.

**Importieren** (Seitenleiste → Importieren):
- **Notion** (Export als „Markdown & CSV“, die ZIP direkt): Seiten, Unterseiten, Bilder; Links werden zu Wikilinks, Datenbanken zu Tabellen
- **Obsidian**-Ordner inkl. `![[Bild]]`-Einbettungen und beliebige **Markdown**-Dateien
- **RemNote**-Markdown-Export: `<>`, `::`, `;;` und `>>>` werden zu Synapse-Karten
- **PDF** (Folien, Skripte): Text mit Überschriften und Listen wird eine Notiz, das Original-PDF hängt an. Gescannte PDFs brauchen vorher OCR
- **Anki** (`.apkg` / `.colpkg`): Lückentext, Umkehrkarten, Bilder und MathJax bleiben erhalten, der **Lernstand** kommt mit (beim Export die Lernplanung einschließen)
- **Quizlet**, Excel und andere Listen: Text einfügen oder `.csv` hineinziehen, eine Karte pro Zeile
- **Word** (`.docx`): Überschriften, Listen, Tabellen, Links, Bilder und Formeln
- Dateien oder Ordner einfach hineinziehen: Synapse erkennt die Herkunft, zeigt vorher, was es gefunden hat, und ein Import lässt sich rückgängig machen

**Optionale KI mit eigenem Schlüssel** – kein separater Chat, sondern dort, wo du gerade arbeitest:
- **Antwort schreiben lassen:** Tippe `Frage >>` – am Zeilenende erscheint **✦ Antwort** (oder `Strg+J`). Die KI
  füllt die Rückseite der Karte aus und nutzt dabei die Notiz als Kontext.
- **Text markieren** → **✦ Erklären** oder **Ändern…**: kürzer, einfacher, als Liste, als Karteikarten oder eine
  eigene Anweisung. Die Stelle wird direkt ersetzt.
- **Beim Lernen:** **✦ Erklären** unter der aufgedeckten Antwort erklärt, *warum* sie stimmt – mit Beispiel und Merksatz.
- **Chat neben der Notiz:** kennt immer die offene Notiz und deine Markierung. Frag etwas oder lass etwas ändern
  („mach Karten zum letzten Abschnitt“, „korrigier die Formel“): die KI ändert die Notiz **live**, jede Änderung lässt
  sich mit einem Klick rückgängig machen. Schnellstart: Karteikarten erstellen, Zusammenfassen, Frag mich ab, Einfacher
  erklären. Mit *Alle Notizen* fragst du über den ganzen Vault.
- Im Erklär-Modus sagt die KI, was falsch war oder fehlte.
- Standardmäßig aus. Ohne Schlüssel gibt es keinen einzigen KI-Knopf; das lokale Modell (Verknüpfungen, Suche,
  Erklär-Modus) braucht nie einen.
- Anbieter (**Einstellungen → KI-Assistent**): OpenAI, Anthropic (Claude), Google Gemini, OpenRouter, Mistral oder ein
  lokales Modell über Ollama / LM Studio (ohne Schlüssel).
- **Dein Schlüssel ist geschützt:** Er wird verschlüsselt gespeichert (ChaCha20 + HMAC mit einem Geräteschlüssel in
  `secret.key`, unter Windows zusätzlich per DPAPI geschützt), danach nie wieder angezeigt (nur die letzten 4 Zeichen)
  und nie an den Browser geschickt. Anfragen gehen vom Synapse-Backend zum gewählten Anbieter – und nur, wenn du eine
  KI-Aktion startest.

<p align="center"><img src="screenshots/ai-demo.gif" alt="Die KI schreibt eine Kartenantwort, erklärt eine markierte Stelle, ergänzt live Karteikarten in der Notiz und erklärt eine Karte beim Lernen" width="860"></p>

**Fragen an Notizen und PDFs** (Seite **Fragen** in der Seitenleiste) – über alles, einen Ordner oder ausgewählte Notizen
und PDFs. Synapse zeigt die passenden Stellen und öffnet sie genau dort, auch ohne KI. Mit KI kommt eine Antwort nur aus
diesen Stellen, mit anklickbaren Quellen; an den Anbieter gehen nur Frage, Unterhaltung und die gefundenen Stellen.
Antworten lassen sich als Notiz oder Karteikarten speichern. Eingescannte PDFs ohne Text werden als solche angezeigt.

**Einstellungen** – Notizordner (Vault) wechseln (jeder Ordner, auch ein bestehender Obsidian-Vault; die Datenbank liegt dann in
`<vault>/.synapse/`), neue Karten pro Tag, gewünschte Behaltensrate, Sprache.

**MCP-Server** – alles ist auch für KI-Assistenten (Claude & Co.) als Tool verfügbar, siehe unten.

## Desktop-App

Die App für dein System gibt es beim [neuesten Release](https://github.com/moritzjh/Synapse/releases/latest):

| System | Datei |
|---|---|
| Windows 10/11 | `Synapse-Setup-<version>-windows-x64.exe` (Installer) oder `Synapse-<version>-windows-x64.zip` (portabel) |
| macOS (Apple Silicon) | `Synapse-<version>-macos-arm64.dmg`. Die App ist noch nicht von Apple signiert: beim ersten Start Rechtsklick → **Öffnen** |
| Linux | `synapse_<version>_amd64.deb` (`sudo apt install ./synapse_*.deb`) oder `synapse-<version>-linux-x64.tar.gz` |

Die App ist natives C++ und nutzt die Web-Ansicht des Systems (WebView2 bzw. WebKit) – kein Electron, kein
mitgelieferter Browser. Deine Notizen liegen in `Dokumente/Synapse`, die Startseite bietet ein Beispiel, ein PDF oder einen Import an. Einen anderen Ordner
wählst du unter **Einstellungen → Allgemein**. MCP-Clients erreichen die laufende App unter `http://127.0.0.1:47110/mcp`.

**Updates:** Die App prüft beim Start, ob es eine neue Version gibt, und zeigt dann oben einen Hinweis. Ein Klick lädt
sie herunter, prüft die SHA-256-Prüfsumme und die Signatur, installiert sie und startet Synapse neu (Windows-Installer, macOS-App,
Linux-`.deb` mit deinem Passwort). Notizen und Einstellungen bleiben erhalten. Abschalten unter **Einstellungen → Updates**.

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

Dann **http://localhost:8080** öffnen. Die Oberfläche gibt es auf Deutsch und Englisch (unten links umschalten).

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
- **Mit einem Computer synchronisieren:** Melde dich im Browser am Server an, öffne dort **Einstellungen → Synchronisieren →
  Auf Verbindung warten** und gib die Adresse des Servers am Computer ein. Vergleiche die Zahl auf beiden Bildschirmen, fertig.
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

**Genaueres Modell:** Unter Einstellungen → „Notizen verknüpfen“ lässt sich
[bekko-embedding-v1-a25m](https://huggingface.co/hotchpotch/bekko-embedding-v1-a25m) (MIT, 234 MB) herunterladen. Es findet in
unserem Test rund 40 % mehr zusammengehörige Notizen, ohne dass der Anteil der falschen steigt. Wer das frühere Modell
paraphrase-multilingual-mpnet-base-v2 geladen hat, kann es weiter benutzen. Der Download ist auf eine feste
Revision festgelegt und wird per SHA-256 geprüft; er landet im Einstellungsordner unter `models/`. Der Vergleich der Modelle
liegt in `scripts/model-eval` (GitHub Action „Model eval“).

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

## Roadmap

1. ✅ Fundament: Notizen, `[[Wikilinks]]`, Backlinks, Volltextsuche, Graph
2. ✅ Lokales Embedding-Modell in C++, HNSW, automatische semantische Kanten
3. ✅ Karteikarten (Basic, Reverse, Listen, Lückentext) mit FSRS
4. ✅ Notion-artiger Editor (Tabellen, Code, Bilder, Diagramme, Slash-Menü)
5. ✅ Prüfungs-Planung, Obsidian-Vault, MCP-Server, minimalistisches UI
6. ✅ Ordner & Unterseiten, Bild-Abdeckung, Datenbanken mit Formeln und Diagrammen, Live-Preview, neuer Graph
7. ✅ Native Desktop-App (Windows, macOS, Linux), Einstellungen, optionale KI mit eigenem Schlüssel, Import aus Notion, Obsidian, RemNote, PDF
8. ⬜ Probeklausur, Login für Server-Installationen, mobile Ansicht, OCR für gescannte PDFs
9. ⬜ Karten mit Formatierung/Bildern, Relationen & Rollups zwischen Datenbanken, Kalender-Ansicht
10. ⬜ Block-Ebene: Embeddings pro Absatz, Block-Referenzen, Ordner/Hierarchie
11. ⬜ Automatische Begriffserkennung + Karten-Vorschläge, Freihand-Zeichnungen
