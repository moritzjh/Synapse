import { useSyncExternalStore } from 'react'
import { earlyTree } from '../early'

/**
 * Whether Synapse can be reached, and what waits to be sent. Every answer to one of our requests tells the
 * former; navigator.onLine does not (a phone in the train is online, but the computer at home is asleep).
 */
export interface Offline {
  /** Nothing can be reached, and there are copies to go on with. */
  offline: boolean
  /** When the copies were made; 0 = there are none. */
  since: number
  ratings: number
  thoughts: number
}

let state: Offline = { offline: false, since: 0, ratings: 0, thoughts: 0 }
let reachable = true
const listeners = new Set<() => void>()
const back = new Set<() => void>()

export function change(patch: Partial<Offline>) {
  const next = { ...state, ...patch }
  next.offline = !reachable && next.since > 0
  if ((Object.keys(next) as (keyof Offline)[]).every((k) => next[k] === state[k])) return
  state = next
  listeners.forEach((l) => l())
}

export const current = () => state
export const isReachable = () => reachable

export const useOffline = (): Offline =>
  useSyncExternalStore((l) => {
    listeners.add(l)
    return () => listeners.delete(l)
  }, current)

/** Called whenever Synapse answers again. */
export function onBack(fn: () => void) {
  back.add(fn)
  return () => void back.delete(fn)
}

export function reached(ok: boolean) {
  if (ok === reachable) return
  reachable = ok
  change({})
  if (ok) back.forEach((fn) => fn())
}

// ---- switched on? ----

const KEY = 'synapse.offline'
const desktop = !!(window as { __SYNAPSE_DESKTOP__?: boolean }).__SYNAPSE_DESKTOP__
const loopback = /^(localhost|127\.|\[::1\]$)/.test(location.hostname)

function chosen(): string | null {
  try {
    return localStorage.getItem(KEY)
  } catch {
    return null
  }
}

/**
 * On the computer Synapse runs on there is nothing to bridge, so it is not even offered there. (localStorage
 * synapse.offline = on still turns it on, for tests and for people who reach their server through an SSH tunnel.)
 */
export const available = !desktop && typeof indexedDB !== 'undefined' && (!loopback || chosen() === 'on')

/** Phones and tablets keep a copy unless told otherwise, other computers only when asked: they may not be one's own. */
export function enabled(): boolean {
  if (!available) return false
  const saved = chosen()
  if (saved === 'on' || saved === 'off') return saved === 'on'
  return matchMedia('(pointer: coarse)').matches || matchMedia('(display-mode: standalone)').matches
}

export function remember(on: boolean) {
  try {
    localStorage.setItem(KEY, on ? 'on' : 'off')
  } catch {
    /* private mode */
  }
}

/** Only with https (or on the computer itself) can the app be opened without a connection. */
export const canStartOffline = () => window.isSecureContext && 'serviceWorker' in navigator

// ---- watching our requests ----

const wrapped = window.fetch
const plainFetch: typeof fetch = async (input, init) =>
  (input === '/api/tree' && (!init?.method || init.method === 'GET') && (await earlyTree(init?.signal))) || wrapped(input, init)
// A proxy in front of Synapse answers for it when it is not running
const GONE = [502, 503, 504]
const PATIENCE_MS = 8000

window.fetch = async (input, init) => {
  if (!enabled()) return plainFetch(input, init)
  const url = new URL(input instanceof Request ? input.url : String(input), location.href)
  if (url.origin !== location.origin || !url.pathname.startsWith('/api/')) return plainFetch(input, init)
  // Bad reception: the request that is repeated all the time must not hang for minutes
  let timer: ReturnType<typeof setTimeout> | undefined
  if (['/api/state', '/api/tree'].includes(url.pathname) && !init?.signal) {
    const stop = new AbortController()
    init = { ...init, signal: stop.signal }
    timer = setTimeout(() => {
      stop.abort()
      reached(false)
    }, PATIENCE_MS)
  }
  try {
    const res = await plainFetch(input, init)
    // the AI route passes on errors of other services
    if (!url.pathname.startsWith('/api/ai/')) reached(!GONE.includes(res.status))
    return res
  } catch (e) {
    if ((e as Error).name !== 'AbortError') reached(false)
    throw e
  } finally {
    clearTimeout(timer)
  }
}
window.addEventListener('offline', () => reached(false))
