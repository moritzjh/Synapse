#!/usr/bin/env bash
# End-to-end check of the optional model: the app downloads it (pinned, checksummed),
# switches to it, re-embeds the eval vault, and we print what it calls similar.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
W="$(mktemp -d)"
cp -r "$ROOT/demo/vault" "$W/vault" && cp "$ROOT"/scripts/model-eval/notes/*.md "$W/vault/"
mkdir "$W/cfg"
SYNAPSE_CONFIG_DIR="$W/cfg" SYNAPSE_VAULT="$W/vault" PORT=8099 "$ROOT/backend/build/synapse" > "$W/log" 2>&1 &
PID=$!
trap 'kill $PID; cat "$W/log"' EXIT
api() { curl -fsS "$@"; }
for i in $(seq 60); do api localhost:8099/api/status >/dev/null 2>&1 && break; sleep 0.5; done
ID=paraphrase-multilingual-mpnet-q8
api -X POST localhost:8099/api/semantic/models/$ID/download >/dev/null
while api localhost:8099/api/semantic/models | grep -q '"running":true'; do sleep 2; done
api localhost:8099/api/semantic/models; echo
api -X POST localhost:8099/api/semantic/models/$ID/use >/dev/null
for i in $(seq 300); do api localhost:8099/api/status | grep -q '"pending":0' && break; sleep 1; done
api localhost:8099/api/status; echo
api localhost:8099/api/notes | python3 -c '
import json, sys, urllib.request
for n in json.load(sys.stdin):
    sim = json.load(urllib.request.urlopen(f"http://localhost:8099/api/notes/{n[\"id\"]}/similar"))
    print(f"{n[\"title\"]:24s} →", ", ".join(f"{s[\"title\"]} {s.get(\"score\", 0):.2f}" for s in sim))
'
# switching back must work too
api -X POST localhost:8099/api/semantic/models/builtin/use >/dev/null 2>&1 || echo "(no builtin model in this run)"
