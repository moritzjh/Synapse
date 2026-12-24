import { t } from './i18n'
import { afterLogout, beforeLogout } from './offline'
import { forgetResume } from './resume'

/** Whether this browser may use Synapse, see backend/src/access.hpp. */
export interface Session {
  required: boolean
  authenticated: boolean
  /** Signing in with a password is possible. */
  password: boolean
  /** May connect and remove other devices. */
  manage: boolean
  /** A connected device talking to the desktop app. */
  remote: boolean
}

const signedOut = new Set<() => void>()

/** Called when the server no longer accepts this browser (removed device, changed password). */
export function onSignedOut(fn: () => void) {
  signedOut.add(fn)
  return () => void signedOut.delete(fn)
}

// Requests are made in many places; the one thing they share is fetch.
const plainFetch = window.fetch.bind(window)
window.fetch = async (input, init) => {
  const res = await plainFetch(input, init)
  if (res.status === 401) {
    const url = new URL(input instanceof Request ? input.url : String(input), location.href)
    if (url.origin === location.origin && !url.pathname.startsWith('/api/auth/')) signedOut.forEach((fn) => fn())
  }
  return res
}

export async function getSession(): Promise<Session> {
  const res = await plainFetch('/api/auth/session', { cache: 'no-store' })
  if (!res.ok) throw new Error(String(res.status))
  return res.json()
}

const ERRORS: Record<string, string> = {
  'code expired': t('Der Code ist abgelaufen. Lass dir in Synapse einen neuen anzeigen.'),
  'wrong code': t('Der Code stimmt nicht. Schau noch einmal nach oder lass dir einen neuen anzeigen.'),
  'wrong password': t('Das Passwort stimmt nicht.'),
  'too many attempts, wait a moment': t('Zu viele Versuche. Warte kurz und versuche es dann noch einmal.'),
  'password too short': t('Das Passwort braucht mindestens 8 Zeichen.'),
}

/** A request about devices or signing in; errors come back in the user's language. */
export async function accessRequest<T = void>(path: string, method = 'GET', body?: object): Promise<T> {
  let res: Response
  try {
    res = await fetch(`/api${path}`, {
      method,
      cache: 'no-store',
      headers: body ? { 'Content-Type': 'application/json' } : undefined,
      body: body && JSON.stringify(body),
    })
  } catch {
    throw new Error(t('Synapse ist nicht erreichbar.'))
  }
  const data = res.status === 204 ? undefined : await res.json().catch(() => ({}))
  if (!res.ok) throw new Error(ERRORS[data?.error] ?? data?.error ?? res.statusText)
  return data as T
}

export const pair = (code: string) => accessRequest('/auth/pair', 'POST', { code: cleanCode(code), name: deviceName() })
export const login = (password: string) => accessRequest('/auth/login', 'POST', { password, name: deviceName() })

export async function logout() {
  if (!(await beforeLogout())) return
  await accessRequest('/auth/logout', 'POST')
  await afterLogout()
  forgetResume()
  location.reload()
}

const CODE_LENGTH = 8
export const cleanCode = (raw: string) => raw.toUpperCase().replace(/[^A-Z0-9]/g, '').slice(0, CODE_LENGTH)
/** "abcd2345" → "ABCD-2345" */
export function formatCode(raw: string) {
  const c = cleanCode(raw)
  return c.length > 4 ? `${c.slice(0, 4)}-${c.slice(4)}` : c
}
export const codeComplete = (raw: string) => cleanCode(raw).length === CODE_LENGTH

/** Takes the code of a scanned QR code (#pair=…) out of the address bar. */
export function takePairCode(): string | null {
  const m = location.hash.match(/^#pair=([\w-]+)$/)
  if (!m) return null
  history.replaceState(null, '', location.pathname + location.search)
  return m[1]
}

/** "iPhone · Safari", to tell the devices apart in the settings. */
export function deviceName() {
  const ua = navigator.userAgent
  const device =
    /iPhone/.test(ua) ? 'iPhone'
    : /iPad/.test(ua) || (/Macintosh/.test(ua) && navigator.maxTouchPoints > 1) ? 'iPad'
    : /Android/.test(ua) ? (/Mobile/.test(ua) ? 'Android' : 'Android-Tablet')
    : /Windows/.test(ua) ? 'Windows'
    : /Macintosh/.test(ua) ? 'Mac'
    : /CrOS/.test(ua) ? 'Chromebook'
    : /Linux/.test(ua) ? 'Linux'
    : ''
  const browser =
    /Edg/.test(ua) ? 'Edge'
    : /OPR|Opera/.test(ua) ? 'Opera'
    : /SamsungBrowser/.test(ua) ? 'Samsung Internet'
    : /Firefox|FxiOS/.test(ua) ? 'Firefox'
    : /Chrome|CriOS/.test(ua) ? 'Chrome'
    : /Safari/.test(ua) ? 'Safari'
    : ''
  return [device, browser].filter(Boolean).join(' · ') || t('Browser')
}
