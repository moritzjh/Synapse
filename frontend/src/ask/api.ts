import { t } from '../i18n'

/** What a question may look at; null = all notes and PDFs. */
export type Scope = { folders?: string[]; notes?: number[]; pdfs?: string[] } | null

/** A piece of a note or of a PDF page. */
export interface Passage {
  kind: 'note' | 'pdf'
  note_id?: number
  pdf?: string
  page?: number
  title: string
  folder?: string
  heading: string
  /** how the passage starts in the note, to find it again */
  anchor: string
  text: string
  /** shares hardly any words or meaning with the question */
  weak?: boolean
}

export interface AskMessage {
  role: 'user' | 'assistant'
  content: string
  passages?: Passage[]
  /** written by the AI (otherwise just the passages that were found) */
  ai?: boolean
  stopped?: boolean
}

export interface PdfSource {
  name: string
  title: string
  version: string
  /** new = its text has not been read yet, empty = scanned, no text */
  status: 'new' | 'ok' | 'empty' | 'unreadable'
  pages: number
  empty_pages: number
  notes: number[]
  url: string
}

export interface Sources {
  pdfs: PdfSource[]
  semantic: boolean
  /** passages still being indexed */
  pending: number
}

export interface ChatSummary {
  id: number
  title: string
  updated_at: number
}

async function request<T>(method: string, path: string, body?: unknown, signal?: AbortSignal): Promise<T> {
  let res: Response
  try {
    res = await fetch(`/api/ask${path}`, {
      method,
      signal,
      headers: body === undefined ? undefined : { 'Content-Type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
    })
  } catch (e) {
    if ((e as Error).name === 'AbortError') throw e
    throw new Error(t('Synapse ist nicht erreichbar.'))
  }
  if (!res.ok) throw Object.assign(new Error((await res.json().catch(() => ({}))).error ?? res.statusText), { status: res.status })
  return res.status === 204 ? (undefined as T) : res.json()
}

export const askApi = {
  search: (q: { question: string; context?: string; scope: Scope; limit?: number }, signal?: AbortSignal) =>
    request<{ passages: Passage[]; semantic: boolean; pending: number }>('POST', '/search', q, signal),
  sources: () => request<Sources>('GET', '/sources'),
  setPdfText: (pdf: { name: string; version: string; title: string; pages: string[] }) => request<Sources>('PUT', '/pdf-text', pdf),
  chats: () => request<ChatSummary[]>('GET', '/chats'),
  chat: (id: number) => request<ChatSummary & { scope: Scope; messages: AskMessage[] }>('GET', `/chats/${id}`),
  createChat: (c: { title: string; scope: Scope; messages: AskMessage[] }) => request<{ id: number }>('POST', '/chats', c),
  updateChat: (id: number, c: { title: string; scope: Scope; messages: AskMessage[] }) => request<{ id: number }>('PUT', `/chats/${id}`, c),
  deleteChat: (id: number) => request<void>('DELETE', `/chats/${id}`),
}

export const pdfUrl = (name: string, page?: number) => `/uploads/${encodeURIComponent(name)}${page ? `#page=${page}` : ''}`

/** "Zelle › Zellkern", "Skript, Seite 5" */
export const sourceName = (p: Passage) =>
  p.kind === 'pdf' ? t('{title}, Seite {page}', { title: p.title, page: p.page ?? 1 }) : [p.title.trim() || t('Ohne Titel'), p.heading].filter(Boolean).join(' › ')

/** Letters and digits only: the same text in the note, in the index and on a PDF page compares equal. */
export const squash = (s: string) =>
  s
    .replace(/\[\[(?:[^\]\n]*\|)?([^\]\n]*)\]\]/g, '$1')
    .toLowerCase()
    .replace(/[^\p{L}\p{N}]+/gu, '')
