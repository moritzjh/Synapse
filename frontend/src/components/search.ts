import { useEffect, useRef, useState } from 'react'
import { api, semanticApi, type SearchHit } from '../api'
import { t } from '../i18n'

export interface Hit extends SearchHit {
  /** found by meaning, not by the words */
  semantic?: boolean
}

/** Full-text search plus notes about the same thing, a moment after the last key press. */
export function useSearch(query: string): Hit[] {
  const [hits, setHits] = useState<Hit[]>([])
  useEffect(() => {
    if (!query.trim()) return setHits([])
    let cancelled = false
    const t = setTimeout(async () => {
      const [text, sem] = await Promise.all([api.search(query).catch(() => []), semanticApi.search(query).catch(() => [])])
      if (cancelled) return // a newer query is already on its way
      const seen = new Set(text.map((h) => h.id))
      setHits([
        ...text,
        ...sem.filter((s) => !seen.has(s.id)).map((s) => ({ id: s.id, title: s.title, snippet: '', semantic: true })),
      ])
    }, 150)
    return () => {
      cancelled = true
      clearTimeout(t)
    }
  }, [query])
  return hits
}

/** The server marks matches with <b>; everything else in a snippet is text. */
export function escapeSnippet(s: string) {
  return s
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/&lt;(\/?)b&gt;/g, '<$1b>')
}

const plain = (s: string) => s.toLowerCase().normalize('NFD').replace(/\p{M}/gu, '')

/** How well `query` fits `text`: 0 = not at all. Letters may be left out ("phsyn" finds Photosynthesis). */
export function fuzzy(query: string, text: string): number {
  const q = plain(query.trim()), s = plain(text)
  if (!q) return 0
  if (s === q) return 100
  if (s.startsWith(q)) return 90 - Math.min(9, s.length / 20)
  const at = s.indexOf(q)
  if (at > 0) return (/[\p{L}\p{N}]/u.test(s[at - 1]) ? 60 : 75) - Math.min(9, at / 10)
  // several words in any order
  const words = q.split(/\s+/)
  if (words.length > 1 && words.every((w) => s.includes(w))) return 50
  let from = 0, gaps = 0, first = true
  for (const c of q.replace(/\s+/g, '')) {
    const i = s.indexOf(c, from)
    if (i < 0) return 0
    if (first && i > 0 && /[\p{L}\p{N}]/u.test(s[i - 1])) return 0 // must begin at a word, or anything matches
    if (!first) gaps += i - from
    first = false
    from = i + 1
  }
  return gaps <= q.length * 2 ? Math.max(1, 40 - gaps) : 0
}

const RECENT_KEY = 'synapse.recent'

/** Notes opened last on this device, newest first. */
export function recentNotes(): number[] {
  try {
    const ids = JSON.parse(localStorage.getItem(RECENT_KEY) ?? '[]')
    return Array.isArray(ids) ? ids.filter((x) => typeof x === 'number') : []
  } catch {
    return []
  }
}

export function rememberNote(id: number) {
  try {
    localStorage.setItem(RECENT_KEY, JSON.stringify([id, ...recentNotes().filter((x) => x !== id)].slice(0, 30)))
  } catch {
    /* private mode */
  }
}

const isMac = /Mac|iPhone|iPad/.test(navigator.platform)
export const PALETTE_KEY = isMac ? '⌘K' : t('Strg+K')

/** Calls `open` on Ctrl+K (⌘K on a Mac, where Ctrl+K deletes the rest of the line). */
export function usePaletteKey(open: () => void) {
  const ref = useRef(open)
  ref.current = open
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (e.key.toLowerCase() !== 'k' || e.altKey || e.shiftKey || !(isMac ? e.metaKey && !e.ctrlKey : e.ctrlKey && !e.metaKey)) return
      e.preventDefault()
      e.stopPropagation()
      if (!e.repeat) ref.current()
    }
    window.addEventListener('keydown', onKey, true) // before the editor
    return () => window.removeEventListener('keydown', onKey, true)
  }, [])
}
