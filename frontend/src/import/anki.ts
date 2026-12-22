import initSqlJs, { type Database } from 'sql.js'
import wasmUrl from 'sql.js/dist/sql-wasm.wasm?url'
import { t } from '../i18n'
import { fieldToText } from './html'
import type { Progress } from './progress'
import { DAY, sm2Difficulty } from './progress'
import { budget, unzip, unzstd, type Budget } from './unzip'

/**
 * Reads an Anki export (.apkg / .colpkg) in the browser – both the legacy
 * format (collection.anki2 / .anki21, plain media) and the current one
 * (collection.anki21b, zstd-compressed database and media).
 */

export interface AnkiCard {
  kind: 'basic' | 'reverse' | 'cloze'
  front: string
  back: string
  /** media file names referenced by the note */
  images: string[]
  /** how well it is known in Anki, by direction (forwards, backwards); missing = never learned */
  progress?: (Progress | undefined)[]
}

export interface AnkiDeck {
  /** deck path, e.g. ["Medizin", "Anatomie"] */
  path: string[]
  cards: AnkiCard[]
}

export interface AnkiPackage {
  decks: AnkiDeck[]
  media: Map<string, Uint8Array>
  /** cards that Anki had put on hold */
  suspended: number
}

const isZstd = (b: Uint8Array) => b.length > 4 && b[0] === 0x28 && b[1] === 0xb5 && b[2] === 0x2f && b[3] === 0xfd
const unz = (b: Uint8Array, left: Budget) => (isZstd(b) ? unzstd(b, left) : b)

type Field = (field: number, value: number | Uint8Array) => void

/** Minimal protobuf reader: calls `on` for every field of a message. */
function readProto(b: Uint8Array, on: Field) {
  let i = 0
  const varint = () => {
    let v = 0
    for (let shift = 0; ; shift += 7) {
      const byte = b[i++]
      v += (byte & 0x7f) * 2 ** shift
      if (byte < 0x80 || i >= b.length) return v
    }
  }
  while (i < b.length) {
    const key = varint()
    const wire = key & 7
    if (wire === 0) on(key >>> 3, varint())
    else if (wire === 2) {
      const len = varint()
      on(key >>> 3, b.subarray(i, i + len))
      i += len
    } else if (wire === 5) i += 4
    else if (wire === 1) i += 8
    else return
  }
}

/** Media list of new exports: MediaEntries { repeated MediaEntry entries = 1 }, MediaEntry { string name = 1 }. */
function mediaEntries(buf: Uint8Array): string[] {
  const names: string[] = []
  readProto(buf, (f, entry) => {
    if (f !== 1 || !(entry instanceof Uint8Array)) return
    let name = ''
    readProto(entry, (f2, v) => {
      if (f2 === 1 && v instanceof Uint8Array) name = new TextDecoder().decode(v)
    })
    names.push(name)
  })
  return names
}

function readMedia(files: Record<string, Uint8Array>, left: Budget): Map<string, Uint8Array> {
  const out = new Map<string, Uint8Array>()
  const index = files['media']
  if (!index) return out
  let names: Record<string, string>
  const raw = unz(index, left)
  try {
    names = JSON.parse(new TextDecoder().decode(raw))
  } catch {
    names = Object.fromEntries(mediaEntries(raw).map((n, i) => [String(i), n]))
  }
  for (const [zipName, name] of Object.entries(names)) {
    const data = files[zipName]
    if (data && name) out.set(name, unz(data, left))
  }
  return out
}

function rows<T>(db: Database, sql: string): T[] {
  const res = db.exec(sql)
  if (!res.length) return []
  const { columns, values } = res[0]
  return values.map((v) => Object.fromEntries(columns.map((c, i) => [c, v[i]])) as T)
}

function deckNames(db: Database): Map<number, string> {
  const map = new Map<number, string>()
  try {
    // schema 18 (current Anki): a decks table, levels separated by \x1f
    for (const d of rows<{ id: number; name: string }>(db, 'SELECT id, name FROM decks'))
      map.set(Number(d.id), d.name.split('\x1f').join('::'))
    if (map.size) return map
  } catch {
    /* legacy schema */
  }
  const [col] = rows<{ decks: string }>(db, 'SELECT decks FROM col')
  for (const d of Object.values(JSON.parse(col?.decks || '{}')) as { id: number; name: string }[])
    map.set(Number(d.id), d.name)
  return map
}

/** {{c1::Antwort::Hinweis}} → {{Antwort}} (Synapse reveals every gap of a cloze note on one card). */
export const clozeToSynapse = (text: string) => text.replace(/\{\{c\d+::(.*?)(?:::[^{}]*?)?\}\}/gs, '{{$1}}')

interface CardRow { id: number; nid: number; ord: number; type: number; queue: number; due: number; odue: number; odid: number; ivl: number; factor: number; reps: number; lapses: number; data: string }

/** How well every card is known: note id → by position of the card. An export without learning progress gives nothing. */
function readProgress(db: Database, now = Date.now()): { by: Map<number, Map<number, Progress>>; suspended: number } {
  const by = new Map<number, Map<number, Progress>>()
  const start = Number(rows<{ crt: number }>(db, 'SELECT crt FROM col')[0]?.crt ?? 0) * 1000
  const last = new Map<number, number>()
  try {
    for (const r of rows<{ cid: number; at: number }>(db, 'SELECT cid, MAX(id) AS at FROM revlog WHERE ease > 0 GROUP BY cid')) last.set(Number(r.cid), Number(r.at))
  } catch {
    /* no log in this file */
  }
  let suspended = 0
  for (const c of rows<CardRow>(db, 'SELECT id, nid, ord, type, queue, due, odue, odid, ivl, factor, reps, lapses, data FROM cards')) {
    if (Number(c.queue) === -1) suspended++
    const type = Number(c.type)
    if (type < 1 || type > 3) continue
    let fsrs: { s?: number; d?: number } = {}
    try {
      const data = JSON.parse(c.data || '{}')
      if (data && typeof data === 'object') fsrs = data
    } catch {
      /* older versions keep other things there */
    }
    const days = Math.max(0, Number(c.ivl)) // negative: seconds, while learning
    const stability = Number(fsrs.s) > 0 ? Number(fsrs.s) : Math.max(0.5, days)
    // in a filtered deck the real date is kept aside
    const at = Number(c.odid) ? Number(c.odue) : Number(c.due)
    const due = type === 2 ? (at > 1e8 ? at * 1000 : start + at * DAY) : now
    const seen = last.get(Number(c.id)) ?? due - Math.max(1, days) * DAY
    if (!by.has(Number(c.nid))) by.set(Number(c.nid), new Map())
    by.get(Number(c.nid))!.set(Number(c.ord), {
      state: type as 1 | 2 | 3,
      stability,
      difficulty: Number(fsrs.d) > 0 ? Number(fsrs.d) : sm2Difficulty(Number(c.factor), stability),
      due,
      last_review: Math.min(now, seen),
      reps: Math.max(1, Number(c.reps)),
      lapses: Math.max(0, Number(c.lapses)),
    })
  }
  return { by, suspended }
}

/** A note with several gaps is several cards in Anki, but one here: as well known as its weakest gap. */
const weakest = (all: Progress[]) => (all.length ? { ...all.reduce((a, b) => (b.stability < a.stability ? b : a)), due: Math.min(...all.map((p) => p.due)) } : undefined)

export async function readAnkiPackage(file: File): Promise<AnkiPackage> {
  const left = budget()
  const files = unzip(new Uint8Array(await file.arrayBuffer()), left)
  const colName = ['collection.anki21b', 'collection.anki21', 'collection.anki2'].find((n) => files[n])
  if (!colName) throw new Error(t('Keine Anki-Sammlung in der Datei gefunden (.apkg oder .colpkg erwartet).'))
  const SQL = await initSqlJs({ locateFile: () => wasmUrl })
  const db = new SQL.Database(unz(files[colName], left))
  try {
    const decks = deckNames(db)
    const notes = rows<{ id: number; flds: string; did: number; ncards: number }>(
      db,
      `SELECT n.id, n.flds,
              (SELECT did FROM cards c WHERE c.nid = n.id ORDER BY c.ord LIMIT 1) AS did,
              (SELECT COUNT(*) FROM cards c WHERE c.nid = n.id) AS ncards
       FROM notes n ORDER BY n.id`,
    )
    let progress: ReturnType<typeof readProgress> = { by: new Map(), suspended: 0 }
    try {
      progress = readProgress(db)
    } catch {
      /* the cards matter more: they come as new ones */
    }
    const { by: learned, suspended } = progress
    const byDeck = new Map<string, AnkiCard[]>()
    for (const n of notes) {
      const fields = n.flds.split('\x1f').map(fieldToText)
      const first = fields[0]?.text ?? ''
      if (!first) continue
      const images = fields.flatMap((f) => f.images)
      const isCloze = /\{\{c\d+::/.test(first)
      const card: AnkiCard = isCloze
        ? { kind: 'cloze', front: clozeToSynapse(first), back: fields[1]?.text ?? '', images }
        : { kind: Number(n.ncards) === 2 ? 'reverse' : 'basic', front: first, back: fields[1]?.text ?? '', images }
      const known = learned.get(Number(n.id))
      if (known) card.progress = isCloze ? [weakest([...known.values()])] : [known.get(0), known.get(1)]
      // a gap that was never learned must not wait until the others are due
      if (isCloze && known && known.size < Number(n.ncards)) card.progress![0]!.due = Math.min(Date.now(), card.progress![0]!.due)
      const deck = decks.get(Number(n.did)) ?? 'Default'
      if (!byDeck.has(deck)) byDeck.set(deck, [])
      byDeck.get(deck)!.push(card)
    }
    return {
      decks: [...byDeck].map(([name, cards]) => ({ path: name.split('::').map((s) => s.trim()).filter(Boolean), cards })),
      media: readMedia(files, left),
      suspended,
    }
  } finally {
    db.close()
  }
}
