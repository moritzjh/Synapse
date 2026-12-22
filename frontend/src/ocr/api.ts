import { t } from '../i18n'

export interface OcrLine {
  t: string
  /** corners (top left, top right, bottom right, bottom left) as fractions of the page */
  q: number[]
  /** words: [first character, end, left, right], left and right as fractions of the line */
  w: [number, number, number, number][]
}

export interface OcrPage {
  state: 'none' | 'ok' | 'empty'
  lines: OcrLine[]
}

export interface OcrStatus {
  installed: boolean
  /** of the download in bytes */
  size: number
  download: { running: boolean; done: number; total: number; error: string }
  /** new scans are read by themselves */
  auto: boolean
  /** false on paired devices */
  manage: boolean
}

export interface PendingFile {
  name: string
  url: string
  kind: 'pdf' | 'image'
  pages: number[]
}

async function request<T>(method: string, path: string, body?: BodyInit, type?: string, signal?: AbortSignal): Promise<T> {
  let res: Response
  try {
    res = await fetch(`/api/ocr${path}`, { method, body, signal, headers: type ? { 'Content-Type': type } : undefined })
  } catch (e) {
    if ((e as Error).name === 'AbortError') throw e
    throw new Error(t('Synapse ist nicht erreichbar.'))
  }
  if (!res.ok) throw Object.assign(new Error((await res.json().catch(() => ({}))).error ?? res.statusText), { status: res.status })
  return res.json()
}
const json = 'application/json'
const place = (name: string, page: number) => `?name=${encodeURIComponent(name)}&page=${page}`

export const ocrApi = {
  status: () => request<OcrStatus>('GET', ''),
  setAuto: (auto: boolean) => request<OcrStatus>('PUT', '', JSON.stringify({ auto }), json),
  download: () => request<OcrStatus>('POST', '/download', '{}', json),
  cancel: () => request<OcrStatus>('POST', '/cancel', '{}', json),
  remove: () => request<OcrStatus>('DELETE', '', '{}', json),
  pending: () => request<PendingFile[]>('GET', '/pending'),
  page: (name: string, page: number) => request<OcrPage>('GET', `/page${place(name, page)}`),
  read: (name: string, page: number, picture: Picture | null, signal?: AbortSignal) =>
    request<OcrPage>('POST', `/page${place(name, page)}&w=${picture?.width ?? 0}&h=${picture?.height ?? 0}`, picture?.gray ?? '', 'application/octet-stream', signal),
}

/** One byte per pixel, 0 = black. */
export interface Picture {
  gray: Uint8Array<ArrayBuffer>
  width: number
  height: number
}
