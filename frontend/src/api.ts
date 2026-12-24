import { lang, t } from './i18n'

export interface NoteSummary {
  id: number
  title: string
  updated_at: number
  /** Vault-relative Markdown file, e.g. "Uni/Bio/Zelle.md". */
  path: string
  created_at?: number
}

/** Display name of a note; new notes start without a title. */
export const titleOf = (title: string) => title.trim() || t('Ohne Titel')

export interface FolderMeta {
  color: string
  icon: string
}

/** A .canvas file of the vault, see canvas/. */
export interface CanvasSummary {
  path: string
  title: string
  updated_at: number
}

export interface Tree {
  folders: string[]
  /** Colour / emoji per folder path, only for customised folders. */
  folder_meta?: Record<string, FolderMeta>
  notes: NoteSummary[]
  /** Notes in these folders are templates. */
  template_folders?: string[]
  canvases?: CanvasSummary[]
}

export interface Note extends NoteSummary {
  content: string
  created_at: number
  /** Saving met a change made elsewhere: `content` has both, `base` is the text that was sent. */
  merged?: boolean
  base?: number
  /** … or both could not be brought together, and the other text is in the history. */
  replaced?: boolean
}

export interface SearchHit {
  id: number
  title: string
  snippet: string
}

export interface GraphEdge {
  source: number
  target: number
  kind: 'link' | 'semantic'
  weight: number
}

export interface GraphData {
  nodes: NoteSummary[]
  edges: GraphEdge[]
}

export async function request<T>(path: string, init?: RequestInit): Promise<T> {
  const res = await fetch(`/api${path}`, {
    headers: { 'Content-Type': 'application/json' },
    ...init,
  })
  if (!res.ok) throw new Error(`${res.status} ${await res.text()}`)
  return res.status === 204 ? (undefined as T) : res.json()
}

/** This window, so that the server can tell its saves from those of another one. */
export const thisWindow = Math.random().toString(36).slice(2) + Date.now().toString(36)

/** The status of a failed `request`. */
export const statusOf = (e: unknown) => (e instanceof Error ? parseInt(e.message, 10) || 0 : 0)

let known: { tag: string; tree: Tree } | null = null

/** The list of notes. The same object as before while nothing has changed, so nothing has to be drawn again either. */
async function tree(): Promise<Tree> {
  const res = await fetch('/api/tree', { headers: known ? { 'If-None-Match': known.tag } : {}, cache: 'no-store' })
  if (res.status === 304 && known) return known.tree
  if (!res.ok) throw new Error(`${res.status} ${await res.text()}`)
  const next: Tree = await res.json()
  const tag = res.headers.get('ETag')
  known = tag ? { tag, tree: next } : null
  return next
}

export const api = {
  listNotes: () => request<NoteSummary[]>('/notes'),
  getNote: (id: number) => request<Note>(`/notes/${id}`),
  createNote: (title: string, content = '', where: { folder?: string; parentId?: number } = {}) =>
    request<Note>('/notes', {
      method: 'POST',
      body: JSON.stringify({ title, content, folder: where.folder, parent_id: where.parentId }),
    }),
  getMarkdown: (id: number) => request<Note & { markdown: string }>(`/notes/${id}?format=markdown`),
  /** `base`: updated_at of the text this edit started from, so that nothing written elsewhere gets lost. */
  updateMarkdown: (id: number, title: string, markdown: string, base?: number) =>
    request<Note>(`/notes/${id}`, { method: 'PUT', body: JSON.stringify({ title, markdown, base, editor: thisWindow }) }),
  /** The note of a day ("2026-12-21"), created if there is none yet. */
  openDaily: (date: string, time: string) => request<{ id: number; created: boolean }>(`/daily/${date}`, { method: 'POST', body: JSON.stringify({ lang, time }) }),
  moveNote: (id: number, folder: string) =>
    request<NoteSummary>(`/notes/${id}/move`, { method: 'PUT', body: JSON.stringify({ folder }) }),
  tree,
  /** Another text than last time: something may have changed (notes, folders, cards, reviews …). */
  state: async (): Promise<string> => (await request<{ state: string }>('/state')).state,
  createFolder: (path: string) => request<{ path: string }>('/folders', { method: 'POST', body: JSON.stringify({ path }) }),
  renameFolder: (from: string, to: string) =>
    request<{ path: string }>('/folders', { method: 'PUT', body: JSON.stringify({ from, to }) }),
  setFolderMeta: (path: string, meta: FolderMeta) =>
    request<void>('/folders/meta', { method: 'PUT', body: JSON.stringify({ path, ...meta }) }),
  deleteFolder: (path: string) => request<void>(`/folders?path=${encodeURIComponent(path)}`, { method: 'DELETE' }),
  updateNote: (id: number, title: string, content: string, base?: number) =>
    request<Note>(`/notes/${id}`, { method: 'PUT', body: JSON.stringify({ title, content, base, editor: thisWindow }) }),
  /** Puts what is still open into the trash, to the note that was deleted elsewhere. `key` is missing if it is not there any more either. */
  keepDeleted: async (id: number, title: string, text: string, markdown: boolean): Promise<{ key?: string }> => {
    const res = await fetch(`/api/notes/${id}`, { method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ title, [markdown ? 'markdown' : 'content']: text }) })
    if (![404, 410].includes(res.status)) throw new Error(`${res.status}`)
    return res.status === 410 ? res.json() : {}
  },
  deleteNote: (id: number) => request<void>(`/notes/${id}`, { method: 'DELETE' }),
  backlinks: (id: number) => request<NoteSummary[]>(`/notes/${id}/backlinks`),
  search: (q: string) => request<SearchHit[]>(`/search?q=${encodeURIComponent(q)}`),
  graph: () => request<GraphData>('/graph'),
}

/** Same rules as the backend parser: [[Target]], [[Target|Alias]], [[Target#Heading]]. */
export function extractWikilinks(text: string): string[] {
  const out = new Set<string>()
  for (const m of text.matchAll(/\[\[([^\]\n]+?)\]\]/g)) {
    const target = m[1].split(/[|#]/)[0].trim()
    if (target) out.add(target)
  }
  return [...out]
}

export interface Neighbor {
  id: number
  title: string
  score: number
}

export type ClozeSegment = { text: string } | { cloze: string }

/** A covered region of an image, in fractions of the image size. */
export interface Mask {
  id: string
  x: number
  y: number
  w: number
  h: number
  label?: string
}

export interface Card {
  id: number
  note_id: number
  note_title: string
  kind: 'basic' | 'reverse' | 'list' | 'cloze' | 'occlusion'
  front: string
  data: { back?: string; items?: string[]; segments?: ClozeSegment[]; src?: string; masks?: Mask[]; source?: { url: string; label: string } }
  state: 0 | 1 | 2 | 3
  due: number
  reps: number
  lapses: number
  stability: number
  intervals?: Record<'1' | '2' | '3' | '4', number>
  exam_date: number | null
  /** What the card is called when a rating is sent later, see offline/. */
  ref?: string
}

/** How well the cards of one note are known right now (only notes that have cards). */
export interface NoteMastery {
  note_id: number
  cards: number
  new: number
  due: number
  /** mean recall probability of the cards studied so far, 0..1 */
  retention: number
}

/** Two cards that are similar in meaning but have different answers. */
export interface ConfusablePair {
  a: Card
  b: Card
  similarity: number
}

export interface ReviewStats {
  due: number
  new: number
  total: number
  reviewed_today: number
}

export interface Status {
  semantic: { enabled: boolean; model: string; indexed: number; pending: number }
  vault: string
}

export interface Exam {
  id: number
  name: string
  date: number
  notes: { id: number; title: string }[]
  progress: {
    cards: number
    new: number
    due: number
    mastered: number
    new_today: number
    predicted_retention: number
  }
}

export interface ExamInput {
  name: string
  /** "2026-12-21", or the exact time in ms */
  date: string | number
  note_ids: number[]
}

export const examApi = {
  list: () => request<Exam[]>('/exams'),
  create: (e: ExamInput) => request<Exam>('/exams', { method: 'POST', body: JSON.stringify(e) }),
  update: (id: number, e: ExamInput) => request<Exam>(`/exams/${id}`, { method: 'PUT', body: JSON.stringify(e) }),
  remove: (id: number) => request<void>(`/exams/${id}`, { method: 'DELETE' }),
}

function scopeQuery(exam: number, path: string) {
  const q = new URLSearchParams()
  if (exam) q.set('exam', String(exam))
  if (path) q.set('path', path)
  const s = q.toString()
  return s ? `?${s}` : ''
}

export const cardApi = {
  confusables: (exam = 0, path = '') =>
    request<{ enabled: boolean; pending: number; pairs: ConfusablePair[] }>(`/confusables${scopeQuery(exam, path)}`),
  /** `at` (unix ms) forecasts that day; `study` = minutes of studying per day assumed until then. */
  mastery: (at = 0, study = 0) => request<NoteMastery[]>(`/mastery${at ? `?at=${at}&study=${study}` : ''}`),
  noteCards: (id: number) => request<Card[]>(`/notes/${id}/cards`),
  /** `ahead`: also the cards that would come back in a few minutes. */
  queue: (exam = 0, path = '', ahead = false) => {
    const query = scopeQuery(exam, path)
    return request<Card[]>(`/review/queue${query}${ahead ? `${query ? '&' : '?'}ahead=1` : ''}`)
  },
  stats: (exam = 0, path = '') => request<ReviewStats>(`/review/stats${scopeQuery(exam, path)}`),
  /** `ref`: the number of a deleted card can belong to another one by now, this name cannot. */
  review: (id: number, rating: 1 | 2 | 3 | 4, ref?: string) =>
    request<Card>(`/cards/${id}/review`, { method: 'POST', body: JSON.stringify({ rating, ref }), keepalive: true }),
}

export interface ExplainOutline {
  passages: number
  headings: string[]
  previous: { ts: number; score: number } | null
  semantic: boolean
}

export interface ExplainResult {
  /** 0..1, passages weighted by length */
  score: number
  semantic: boolean
  passages: { heading: string; text: string; status: 'covered' | 'partial' | 'missing'; missing_terms: string[] }[]
  previous: { ts: number; score: number } | null
}

export const explainApi = {
  outline: (id: number) => request<ExplainOutline>(`/notes/${id}/explain`, { method: 'POST', body: '{}' }),
  compare: (id: number, text: string) => request<ExplainResult>(`/notes/${id}/explain`, { method: 'POST', body: JSON.stringify({ text }) }),
}

/** The two passages that make notes similar; empty while they are not read yet. */
export interface Why {
  here?: { text: string }
  there?: { text: string }
}

export const semanticApi = {
  similar: (id: number) => request<Neighbor[]>(`/notes/${id}/similar`),
  why: (id: number, other: number) => request<Why>(`/notes/${id}/similar/${other}/why`),
  /** Notes the user does not find similar to this one. */
  unlike: (id: number) => request<Neighbor[]>(`/notes/${id}/unlike`),
  setUnlike: (id: number, other: number, on: boolean) => request<void>(`/notes/${id}/unlike/${other}`, { method: on ? 'PUT' : 'DELETE' }),
  search: (q: string) => request<Neighbor[]>(`/semantic-search?q=${encodeURIComponent(q)}`),
  status: () => request<Status>('/status'),
}
