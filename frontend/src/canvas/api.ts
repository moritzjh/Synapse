import type { CanvasSummary } from '../api'

export interface CanvasFile extends CanvasSummary {
  /** false: the file is not a canvas */
  readable: boolean
  text: string
  hash: string
}

export class CanvasError extends Error {
  status: number
  constructor(status: number, message: string) {
    super(message)
    this.status = status
  }
}

async function call<T>(path: string, init?: RequestInit): Promise<T> {
  const res = await fetch(`/api/canvas${path}`, { cache: 'no-store', headers: init?.body ? { 'Content-Type': 'application/json' } : undefined, ...init })
  if (!res.ok) throw new CanvasError(res.status, await res.text())
  return res.status === 204 ? (undefined as T) : res.json()
}
const put = (body: object, extra?: RequestInit) => ({ method: 'PUT', body: JSON.stringify(body), ...extra })

export const canvasApi = {
  get: (path: string) => call<CanvasFile>(`?path=${encodeURIComponent(path)}`),
  create: (folder: string, title: string, text = '') => call<CanvasSummary & { hash: string }>('', { method: 'POST', body: JSON.stringify({ folder, title, text }) }),
  /** `copy`: if the file is not the one with hash `base`, keep that other version beside it. */
  save: (path: string, text: string, base: string, copy = false, last = false) =>
    call<CanvasSummary & { hash: string }>('', put({ path, text, base, copy }, last ? { keepalive: text.length < 50_000 } : undefined)),
  move: (path: string, folder: string, title: string) => call<CanvasSummary>('/move', put({ path, folder, title })),
  remove: (path: string) => call<void>(`?path=${encodeURIComponent(path)}`, { method: 'DELETE' }),
  search: (q: string) => call<{ path: string; title: string; snippet: string }[]>(`/search?q=${encodeURIComponent(q)}`),
}

/** Address of an image or PDF of the vault. */
export const vaultFile = (path: string) => `/api/canvas/file?path=${encodeURIComponent(path)}`
