import { request, type Note } from '../api'

/** A text the note had before; see backend/src/history.hpp. */
export interface Version {
  id: number
  /** when this text was last changed (unix ms) */
  at: number
  reason: string
  title: string
  size: number
}

export interface TrashEntry {
  key: string
  title: string
  /** where it was, "" = top level */
  folder: string
  /** same for all notes that were deleted together with their folder */
  batch: string
  batch_name: string
  at: number
  /** a canvas file; missing for notes */
  kind?: 'canvas'
}

export const historyApi = {
  list: (note: number) => request<Version[]>(`/notes/${note}/versions`),
  get: (note: number, version: number) => request<Version & { content: string }>(`/notes/${note}/versions/${version}`),
  /** `undo` is the version that holds the text from before. */
  restore: (note: number, version: number) => request<Note & { undo: number }>(`/notes/${note}/versions/${version}/restore`, { method: 'POST' }),
  /** Keeps the current text before the AI changes it. */
  keep: (note: number, reason: 'ai' | 'import') => request<void>(`/notes/${note}/versions`, { method: 'POST', body: JSON.stringify({ reason }) }),
}

export const trashApi = {
  list: () => request<TrashEntry[]>('/trash'),
  get: (key: string) => request<TrashEntry & { content: string }>(`/trash/item?key=${encodeURIComponent(key)}`),
  restore: (keys: string[]) => request<{ restored: number[]; failed: number; canvases: number }>('/trash/restore', { method: 'POST', body: JSON.stringify({ keys }) }),
  purge: (keys: string[] | 'all') => request<{ removed: number }>('/trash/purge', { method: 'POST', body: JSON.stringify({ keys }) }),
}
