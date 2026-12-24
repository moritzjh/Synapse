import type { Passage, Scope } from '../ask/api'
import { t } from '../i18n'

/** Where a statement comes from. */
export interface Ref {
  /** key of the source, "note:…" or "pdf:…" */
  s: string
  heading: string
  page?: number
}

/** One statement taken from the sources. `n` stays the same as long as the statement exists. */
export interface Fact {
  n: number
  t: string
  r: Ref[]
}

export interface Topic {
  title: string
  facts: Fact[]
  /** next number for a statement */
  next: number
  /** the page as the AI wrote it, with [n] for the statements it uses */
  raw?: string
  summary?: string
}

export interface SourceInfo {
  hash: string
  title: string
  kind: 'note' | 'pdf'
  pdf?: string
}

/** What is known from the sources so far. */
export interface State {
  sources: Record<string, SourceInfo>
  topics: Record<string, Topic>
}

/** Work that is not finished: requests still to be made, proposals still to be decided. */
export interface Run {
  phase: 'read' | 'write' | 'review'
  /** requests made, and how many may be made before asking again */
  used: number
  limit: number
  /** how many were expected, for the progress bar */
  expected: number
  /** sources still to be read; `at` = passages of the first one that are done */
  queue: string[]
  at: number
  /** at most so many passages in one request, after an answer that was cut off */
  most?: number
  /** statements the source being read had before, in case it cannot be read now */
  old: { topic: string; fact: Fact; ref: Ref }[]
  reading?: SourceInfo
  /** topics whose page still has to be written */
  write: string[]
  /** topics with a new page to decide on */
  proposed: string[]
  accepted: number
  state: State
  problems: string[]
}

export interface WikiPageInfo {
  key: string
  /** Markdown as it was when it was accepted */
  base: string
  note_id: number | null
  title?: string
  updated_at?: number
  markdown?: string
  /** changed by hand since */
  edited?: boolean
}

export interface WikiSummary {
  id: number
  title: string
  folder: string
  pages: number
  unfinished: boolean
}

export interface Wiki {
  id: number
  title: string
  folder: string
  scope: Scope
  state: State | null
  run: Run | null
  rev: number
  pages: WikiPageInfo[]
}

export interface Source {
  key: string
  kind: 'note' | 'pdf'
  title: string
  folder: string
  chars: number
  hash: string
  status: 'ok' | 'new' | 'empty' | 'unreadable'
  note_id?: number
  pdf?: string
}

export const INDEX = '_index'

async function request<T>(method: string, path: string, body?: unknown): Promise<T> {
  let res: Response
  try {
    res = await fetch(`/api/wikis${path}`, {
      method,
      headers: body === undefined ? undefined : { 'Content-Type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
    })
  } catch {
    throw new Error(t('Synapse ist nicht erreichbar.'))
  }
  if (!res.ok) throw Object.assign(new Error(explain((await res.json().catch(() => ({}))).error ?? res.statusText)), { status: res.status })
  return res.status === 204 ? (undefined as T) : res.json()
}

function explain(msg: string): string {
  if (/uses this folder already/.test(msg)) return t('Ein anderes Wiki nutzt diesen Ordner schon.')
  if (/could not be linked to/.test(msg)) return t('Der Name darf keine der Zeichen [ ] | # ^ enthalten.')
  if (/in another window/.test(msg)) return t('An diesem Wiki wird gerade in einem anderen Fenster gearbeitet. Lade die Seite neu.')
  if (/has changed meanwhile|was deleted meanwhile/.test(msg)) return t('Diese Seite wurde inzwischen geändert. Sieh dir den Vorschlag noch einmal an.')
  if (/has become too large/.test(msg)) return t('Dieses Wiki ist zu groß geworden. Wähle weniger Quellen aus.')
  return msg
}

export const wikiApi = {
  list: () => request<WikiSummary[]>('GET', ''),
  create: (w: { title: string; folder: string; scope: Scope }) => request<Wiki>('POST', '', w),
  get: (id: number) => request<Wiki>('GET', `/${id}`),
  update: (id: number, w: { title?: string; scope?: Scope }) => request<Wiki>('PUT', `/${id}`, w),
  forget: (id: number) => request<void>('DELETE', `/${id}`),
  sources: (id: number) => request<Source[]>('GET', `/${id}/sources`),
  text: (id: number, key: string) => request<{ key: string; title: string; hash: string; passages: Passage[] }>('POST', `/${id}/text`, { key }),
  saveRun: (id: number, rev: number, run: Run | null, state?: State) => request<{ rev: number }>('PUT', `/${id}/run`, { rev, run, ...(state ? { state } : {}) }),
  apply: (id: number, p: { key: string; title: string; markdown: string; base?: string; seen: number }) => request<{ note_id: number }>('POST', `/${id}/pages`, p),
  drop: (id: number, p: { key: string; seen: number }) => request<void>('POST', `/${id}/pages/drop`, p),
}

/** Markdown the way it will be saved, so that comparing finds only real changes. */
export async function normalize(markdown: string): Promise<{ markdown: string; doc: import('../editor/doc').Doc }> {
  const res = await fetch('/api/markdown', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ markdown, normalize: true }) })
  if (!res.ok) throw new Error(t('Synapse ist nicht erreichbar.'))
  return res.json()
}
