#!/usr/bin/env bash
# Checks that an embedding model links related notes: starts the server on a
# temporary vault, adds three notes and expects the two about cells to be
# each other's closest match.
#   ./scripts/smoke_model.sh models/multilingual-e5-small-q8 [path/to/synapse]
set -euo pipefail
MODEL="$1"
BIN="${2:-./backend/build/synapse}"
TMP="$(mktemp -d)"
PORT=18555
SYNAPSE_CONFIG_DIR="$TMP/cfg" SYNAPSE_VAULT="$TMP/vault" SYNAPSE_DB="$TMP/db.sqlite" SYNAPSE_MODEL="$MODEL" PORT=$PORT "$BIN" > "$TMP/log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null; rm -rf "$TMP"' EXIT
for _ in $(seq 50); do curl -fs "localhost:$PORT/api/status" >/dev/null && break; sleep 0.2; done
note() { curl -fs -X POST "localhost:$PORT/api/notes" -H 'Content-Type: application/json' -d "$1" | sed 's/.*"id":\([0-9]*\).*/\1/'; }
A=$(note '{"title":"Mitochondrien","markdown":"Die Mitochondrien sind die Kraftwerke der Zelle und erzeugen ATP durch Zellatmung."}')
B=$(note '{"title":"Zellatmung","markdown":"Bei der Zellatmung wird Glukose in den Mitochondrien zu ATP, Wasser und CO2 abgebaut."}')
note '{"title":"Französische Revolution","markdown":"1789 stürmten Pariser Bürger die Bastille; die Monarchie wurde gestürzt."}' >/dev/null
for _ in $(seq 100); do [ "$(curl -fs "localhost:$PORT/api/status" | grep -o '"pending":[0-9]*')" = '"pending":0' ] && break; sleep 0.2; done
TOP=$(curl -fs "localhost:$PORT/api/notes/$A/similar" | grep -o '"id":[0-9]*' | head -1 | cut -d: -f2)
cat "$TMP/log"
curl -fs "localhost:$PORT/api/notes/$A/similar"; echo
[ "$TOP" = "$B" ] && echo "✓ model links related notes" || { echo "✗ expected note $B first, got $TOP"; exit 1; }
