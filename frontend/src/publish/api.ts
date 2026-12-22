import { t } from '../i18n'

/** A note published under a link; see backend/src/shares.hpp. */
export interface Share {
  id: number
  /** null: the note is in the trash, the link is off */
  note_id: number | null
  path: string
  title: string
  /** updated_at of the note when it was published */
  version: number
  created_at: number
  updated_at: number
  password: boolean
  expires_at: number | null
  expired: boolean
  size: number
}

export interface Shares {
  /** Why there can be no links here: the desktop app, or a server without a password. */
  missing: '' | 'desktop' | 'password'
  enabled: boolean
  pages: Share[]
}

const ERRORS: Record<number, string> = {
  409: t('Links sind hier gerade nicht möglich.'),
  413: t('Die Seite ist zu groß für einen Link. Speichere sie als Datei.'),
}

async function call<T>(path: string, method = 'GET', body?: object): Promise<T> {
  let res: Response
  try {
    res = await fetch(`/api/shares${path}`, { method, cache: 'no-store', headers: body && { 'Content-Type': 'application/json' }, body: body && JSON.stringify(body) })
  } catch {
    throw new Error(t('Synapse ist nicht erreichbar.'))
  }
  if (!res.ok) throw new Error(ERRORS[res.status] ?? t('Das hat nicht geklappt. Versuche es noch einmal.'))
  return res.status === 204 ? (undefined as T) : res.json()
}

export interface ShareOptions {
  password?: string | null
  expires_at?: number | null
}

export const shareApi = {
  get: () => call<Shares>(''),
  enable: (enabled: boolean) => call<Shares>('', 'PUT', { enabled }),
  publish: (body: { note_id: number; title: string; html: string; version: number } & ShareOptions) => call<Share>('', 'POST', body),
  update: (id: number, body: ShareOptions) => call<Share>(`/${id}`, 'PUT', body),
  remove: (id: number) => call<void>(`/${id}`, 'DELETE'),
}

export const shareUrl = (s: Share) => location.origin + s.path

/** Who can open a link with the address this browser uses right now. */
export function reach(host = location.hostname): 'here' | 'network' | 'internet' {
  if (host === 'localhost' || host === '[::1]' || /^127\./.test(host)) return 'here'
  if (/^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.|100\.(6[4-9]|[789]\d|1[01]\d|12[0-7])\.|\[f[cd]|\[fe80)/i.test(host) || /\.(local|lan|home|internal|ts\.net|fritz\.box)$/i.test(host) || !host.includes('.')) return 'network'
  return 'internet'
}
