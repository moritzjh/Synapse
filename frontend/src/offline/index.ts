import { locale, t } from '../i18n'
import * as outbox from './outbox'
import { exchange, removeAll, removeCopies, wake } from './pack'
import { available, canStartOffline, current, enabled, isReachable, onBack, remember } from './state'

const FRESH_MS = 10 * 60_000

let failedAt = 0
let signedIn = false
const update = () => {
  if (!signedIn || !enabled() || document.visibilityState !== 'visible') return
  exchange().then(() => (failedAt = 0), () => (failedAt = Date.now()))
}

/** Prepared before the page is shown, so that it knows whether it has something to go on with. */
export const awake: Promise<void> = available ? wake() : Promise.resolve()

let started = false
/** Called once somebody is signed in: keeps the copies fresh and sends what is waiting. */
export function start() {
  if (!available) return
  if (!signedIn) {
    signedIn = true
    void awake.then(update)
  }
  if (started) return
  started = true
  onBack(update)
  document.addEventListener('visibilitychange', () => (Date.now() - current().since > FRESH_MS || waits()) && update())
  setInterval(() => {
    if (!isReachable()) return // the next answer to any request starts it
    if ((waits() || Date.now() - current().since > FRESH_MS) && Date.now() - failedAt > 60_000) update()
  }, 15_000)
  void setUpWorker()
}

const waits = () => current().ratings + current().thoughts > 0

/** The app itself, for a start without a connection: see worker/sw.js. */
async function setUpWorker() {
  if (!canStartOffline() || import.meta.env.DEV) return
  try {
    if (enabled()) await navigator.serviceWorker.register('/sw.js', { updateViaCache: 'none' })
    else await removeWorker()
  } catch {
    /* storage is blocked: everything but the start works */
  }
}

async function removeWorker() {
  if (!('serviceWorker' in navigator)) return
  for (const r of await navigator.serviceWorker.getRegistrations()) await r.unregister()
  if ('caches' in window) for (const name of await caches.keys()) if (name.startsWith('synapse-')) await caches.delete(name)
}

/** "3 Bewertungen und 1 Gedanke" */
export function inWords({ ratings, thoughts }: { ratings: number; thoughts: number } = current()): string {
  const r = ratings === 1 ? t('1 Bewertung') : t('{n} Bewertungen', { n: ratings })
  const g = thoughts === 1 ? t('1 Gedanke') : t('{n} Gedanken', { n: thoughts })
  return ratings && thoughts ? t('{a} und {b}', { a: r, b: g }) : thoughts ? g : r
}

const agoFmt = new Intl.RelativeTimeFormat(locale, { numeric: 'auto' })
/** "vor 3 Stunden" */
export function ago(ms: number) {
  const min = Math.round((ms - Date.now()) / 60_000)
  if (min > -1) return t('gerade eben')
  if (min > -60) return agoFmt.format(min, 'minute')
  if (min > -60 * 24) return agoFmt.format(Math.round(min / 60), 'hour')
  return agoFmt.format(Math.round(min / 60 / 24), 'day')
}

/** Before everything on this device is removed: sends what is waiting, and asks if that does not work. */
async function mayLose(): Promise<boolean> {
  if (!available) return true
  outbox.holdBack()
  if (!(await outbox.count().catch(() => 0))) return true
  await Promise.race([outbox.flush().catch(() => {}), new Promise((ok) => setTimeout(ok, 6000))])
  if (!(await outbox.count().catch(() => 0))) return true
  return confirm(t('Noch nicht gesendet: {what}. Das geht dann verloren. Trotzdem fortfahren?', { what: inWords() }))
}

/** Around signing out: false = better not. */
export const beforeLogout = mayLose
export async function afterLogout() {
  if (!available) return
  await removeAll()
  await removeWorker().catch(() => {})
}

/** Synapse does not know this device any more: the copies go, what was not sent waits for the next sign-in. */
export async function locked() {
  signedIn = false
  if (available) await removeCopies()
}

export async function switchOn() {
  remember(true)
  void setUpWorker()
  await exchange()
}

export async function switchOff(): Promise<boolean> {
  if (!(await mayLose())) return false
  remember(false)
  await removeAll()
  await removeWorker().catch(() => {})
  return true
}
