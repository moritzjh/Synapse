import type { NoteSummary } from '../api'

/** Titles of all notes, prepared once per list of notes, because the text is looked through after every key. */
export interface Titles {
  /** lower case → as written */
  byLower: Map<string, string>
  /** the first word of a title (or its first character, if that belongs to no word) → titles, longest first */
  byStart: Map<string, string[]>
}

const WORD = /[\p{L}\p{N}_]+/gu
const IN_WORD = /[\p{L}\p{N}_]/u
const FIRST_WORD = /^[\p{L}\p{N}_]+/u

/** Lower case with every character where it was ("İ" would become two). */
export function lower(s: string) {
  const l = s.toLowerCase()
  return l.length === s.length ? l : [...s].map((c) => (c.toLowerCase().length === c.length ? c.toLowerCase() : c)).join('')
}

const start = (s: string) => FIRST_WORD.exec(s)?.[0] ?? s[0]

let last: { notes: NoteSummary[]; titles: Titles } | null = null

export function titlesOf(notes: NoteSummary[]): Titles {
  if (last?.notes === notes) return last.titles
  const byLower = new Map<string, string>(), byStart = new Map<string, string[]>()
  for (const { title } of notes) if (title.trim()) byLower.set(lower(title), title)
  for (const title of byLower.values()) {
    if (title.length < 3 || /^\d+$/.test(title)) continue // too short to mean the note
    const l = lower(title), same = byStart.get(start(l))
    if (same) same.push(l)
    else byStart.set(start(l), [l])
  }
  for (const list of byStart.values()) list.sort((a, b) => b.length - a.length)
  last = { notes, titles: { byLower, byStart } }
  return last.titles
}

/** Where titles stand in a text as whole words: position and all titles that fit there, longest first. */
export type Mention = [at: number, titles: string[]]

export function mentions(text: string, { byStart }: Titles): Mention[] {
  const out: Mention[] = []
  const low = lower(text)
  const look = (at: number, key: string) => {
    const fits = byStart.get(key)?.filter((l) => low.startsWith(l, at) && !IN_WORD.test(charAt(text, at + l.length)))
    if (fits?.length) out.push([at, fits])
  }
  let done = 0
  // between words, for titles like "(a+b)²"
  const gap = (to: number) => {
    for (let i = done && done + 1; i < to; i++) if (byStart.has(low[i])) look(i, low[i])
  }
  for (const m of low.matchAll(WORD)) {
    gap(m.index)
    look(m.index, m[0])
    done = m.index + m[0].length
  }
  gap(low.length)
  return out
}

const charAt = (s: string, i: number) => (i < s.length ? String.fromCodePoint(s.codePointAt(i)!) : '')
