import { request, type Card, type NoteSummary, type ReviewStats, type Tree } from '../api'
import { all, COPIES, empty, get, keys, tx } from './db'
import * as outbox from './outbox'
import type { Delivered, Item, Rating } from './outbox'
import { change, current, enabled } from './state'

/** Copies of the notes and cards on this device: fetching them, learning with them, removing them. */

interface OfflineCard extends Card {
  ref: string
  /** How far away the card is after "again", "hard" or "good" followed by a "good". */
  then?: Record<'1' | '2' | '3', number>
  /** Rated here, and not known to the copy from the computer yet. */
  rated?: number
  /** The step before a card is really learned: where "good" puts it. */
  step?: number
  order: number
}
interface Pack {
  vault: string
  at: number
  /** What the clock of this device is off, if it is more than a little. */
  clock: number
  newToday: number
  newPerDay: number
  notes: NoteSummary[]
  /** Pictures in each note */
  images: Record<number, string[]>
}
interface Text {
  id: number
  updated_at: number
  content: string
}

const MINUTE = 60_000
const DAY = 86_400_000
const MAX_IMAGES = 50 * 1024 * 1024
const MAX_IMAGE = 8 * 1024 * 1024
const BATCH = 100
const QUEUE = 100 // as many as the server hands out at once
const LEARN_AHEAD = 20 * MINUTE

/** The time as Synapse has it. */
let clock = 0
let vault = ''
export const now = () => Date.now() + clock
const today = () => new Date(now()).toDateString()

/** Whether something that waits was made with the notes that are open here. Others are not shown to anybody. */
export const isOurs = (item: Item) => vault !== '' && item.vault === vault

/** Copies are there and may be used. */
export const ready = () => enabled() && vault !== ''

/** Reads what is there from last time. */
export async function wake() {
  try {
    await outbox.count()
    if (!enabled()) return
    const pack = await get<Pack>('meta', 'pack')
    if (!pack) return
    adopt(pack)
  } catch {
    /* no storage (private window): Synapse works as before */
  }
}

function adopt(pack: Pack) {
  clock = pack.clock
  vault = pack.vault
  change({ since: pack.at })
}

// ---- fetching ----

let generation = 0 // the copies were removed: what is still being fetched must not come back
class Outdated extends Error {}

export async function refresh(): Promise<void> {
  if (!enabled()) return
  const mine = generation
  const check = () => {
    if (mine !== generation) throw new Outdated()
  }
  const got = await request<{ vault: string; now: number; cards: OfflineCard[]; new_today: number; new_per_day: number; notes: NoteSummary[] }>('/offline/pack')
  check()
  const before = await get<Pack>('meta', 'pack')
  // other notes than last time: a different vault, or a different Synapse at this address
  if (before && before.vault !== got.vault) await empty(COPIES)
  const off = got.now - Date.now()
  const kept = new Set(await keys('texts'))
  const known = new Map((await all<Text>('texts')).map((x) => [x.id, x.updated_at]))
  const pack: Pack = {
    vault: got.vault,
    at: Date.now(),
    clock: Math.abs(off) > MINUTE ? off : 0,
    newToday: got.new_today,
    newPerDay: got.new_per_day,
    notes: got.notes.filter((n) => kept.has(n.id)),
    images: before?.vault === got.vault ? before.images : {},
  }
  check()
  await tx(['meta', 'cards', 'outbox'], 'readwrite', (s) => {
    const cards = s('cards')
    const waiting = s('outbox').getAll() as IDBRequest<Item[]>
    let unsent = new Set<string>()
    waiting.onsuccess = () => {
      unsent = new Set(waiting.result.flatMap((i) => (i.kind === 'rating' ? [i.ref] : [])))
      if (!unsent.size) s('meta').delete('fresh')
    }
    const old = cards.getAll() as IDBRequest<OfflineCard[]>
    old.onsuccess = () => {
      const here = new Map(old.result.map((c) => [c.ref, c]))
      cards.clear()
      got.cards.forEach((c, order) => {
        const mine = here.get(c.ref)
        // rated while the copy was on its way
        const newer = mine && ((mine.rated ?? 0) > got.now - MINUTE || unsent.has(c.ref))
        cards.put(newer ? { ...mine, order } : { ...c, order })
      })
    }
    s('meta').put(pack, 'pack')
  })
  adopt(pack)

  // the notes, only those that changed
  const save = () => tx(['meta'], 'readwrite', (s) => void s('meta').put(pack, 'pack'))
  let missing = got.notes.filter((n) => known.get(n.id) !== n.updated_at).map((n) => n.id)
  while (missing.length) {
    const texts = await request<Text[]>('/offline/notes', { method: 'POST', body: JSON.stringify({ ids: missing.slice(0, BATCH) }) })
    check()
    if (!texts.length) {
      missing = missing.slice(BATCH) // deleted meanwhile
      continue
    }
    await tx(['texts'], 'readwrite', (s) => texts.forEach((x) => s('texts').put(x)))
    for (const x of texts) {
      kept.add(x.id)
      pack.images[x.id] = pictures(x.content)
    }
    // the answer is in the same order; what it left out before its last note does not exist any more
    missing = missing.slice(missing.indexOf(texts[texts.length - 1].id) + 1)
  }
  const wanted = new Set(got.notes.map((n) => n.id))
  await tx(['texts'], 'readwrite', (s) => kept.forEach((id) => !wanted.has(id as number) && s('texts').delete(id)))
  for (const id of Object.keys(pack.images)) if (!wanted.has(Number(id))) delete pack.images[Number(id)]
  pack.notes = got.notes.filter((n) => kept.has(n.id))
  check()
  await save()
  await fetchImages([...got.cards.map((c) => c.data.src ?? ''), ...got.notes.flatMap((n) => pack.images[n.id] ?? [])], check)
  void navigator.storage?.persist?.().catch(() => {})
}

const isUpload = (src: unknown): src is string => typeof src === 'string' && src.startsWith('/uploads/')

/** The addresses of all pictures in a note. */
function pictures(content: string): string[] {
  if (!content.includes('/uploads/')) return []
  const out = new Set<string>()
  try {
    JSON.parse(content, (key, value) => {
      if (key === 'src' && isUpload(value)) out.add(value)
      return value
    })
  } catch {
    /* plain text */
  }
  return [...out]
}

async function fetchImages(list: string[], check: () => void) {
  const wanted = new Set(list.filter(isUpload))
  const have = new Map<string, number>()
  for (const src of (await keys('images')) as string[]) if (wanted.has(src)) have.set(src, (await get<Blob>('images', src))?.size ?? 0)
  await tx(['images'], 'readwrite', (s) => {
    const cursor = s('images').openKeyCursor()
    cursor.onsuccess = () => {
      const c = cursor.result
      if (!c) return
      if (!wanted.has(c.key as string)) s('images').delete(c.key)
      c.continue()
    }
  })
  let bytes = [...have.values()].reduce((a, b) => a + b, 0)
  for (const src of wanted) {
    if (have.has(src)) continue
    if (bytes > MAX_IMAGES) return
    const res = await fetch(src)
    if (!res.ok) continue
    const blob = await res.blob()
    check()
    if (blob.size > MAX_IMAGE || !blob.type.startsWith('image/')) continue
    bytes += blob.size
    await tx(['images'], 'readwrite', (s) => void s('images').put(blob, src))
  }
}

// ---- keeping both sides up to date ----

let busy: Promise<Delivered> | undefined

/** Sends what is waiting, then fetches the current state. In this order, or the copy would lack what was just learned. */
export function exchange(): Promise<Delivered> {
  busy ??= (async () => {
    const done = await outbox.flush()
    // what is still waiting could not be sent, or belongs to other notes
    if (enabled()) await refresh()
    return done
  })().finally(() => (busy = undefined))
  return busy
}

/** Forgets the notes and cards. What was not sent yet stays: it exists nowhere else. */
export async function removeCopies() {
  generation++
  vault = ''
  clock = 0
  change({ since: 0 })
  try {
    await empty(COPIES)
  } catch {
    /* there is no storage */
  }
}

/** For logging out: nothing stays on this device. */
export async function removeAll() {
  await removeCopies()
  try {
    await empty(['outbox'])
    await outbox.count()
  } catch {
    /* there is no storage */
  }
}

// ---- learning ----

/**
 * Rates a card: written down here, and on its way to Synapse with the next flush() after outbox.holdBack().
 * The answer takes it back, as if nothing had happened.
 */
export async function rate(card: Card, rating: Rating['rating']): Promise<() => Promise<void>> {
  const ref = card.ref!
  let at = now()
  const db = await outbox.waiting()
  // two ratings of a card never have the same time
  for (const i of db) if (i.kind === 'rating' && i.ref === ref && i.at >= at) at = i.at + 1
  const key = `${ref}@${at}`
  const mine = vault
  const day = today()
  let before: OfflineCard | undefined
  outbox.holdBack(key)
  await tx(['outbox', 'cards', 'meta'], 'readwrite', (s) => {
    s('outbox').put({ kind: 'rating', key, vault, ref, at, rating } satisfies Rating)
    const req = s('cards').get(ref) as IDBRequest<OfflineCard | undefined>
    req.onsuccess = () => {
      const c = (before = req.result)
      if (!c) return
      if (c.state === 0) {
        const fresh = s('meta').get('fresh') as IDBRequest<Record<string, number> | undefined>
        fresh.onsuccess = () => s('meta').put({ [day]: (fresh.result?.[day] ?? 0) + 1 }, 'fresh')
      }
      s('cards').put(after(c, rating, at))
    }
  })
  await outbox.count()
  return () =>
    tx(['outbox', 'cards', 'meta'], 'readwrite', (s) => {
      s('outbox').delete(key)
      if (!before || vault !== mine) return
      s('cards').put(before)
      if (before.state !== 0) return
      const fresh = s('meta').get('fresh') as IDBRequest<Record<string, number> | undefined>
      fresh.onsuccess = () => s('meta').put({ ...fresh.result, [day]: Math.max(0, (fresh.result?.[day] ?? 0) - 1) }, 'fresh')
    })
}

/**
 * Where the card goes next, as an estimate until Synapse calculates it (backend/src/fsrs.cpp). The short steps
 * of new and forgotten cards are the same as there, so that a card comes back in this session.
 */
function after(c: OfflineCard, rating: Rating['rating'], at: number): OfflineCard {
  const next: OfflineCard = { ...c, rated: at, reps: c.reps + 1, intervals: undefined }
  const later = (ms: number) => ({ ...next, state: 2 as const, step: undefined, due: at + ms })
  const known = c.intervals?.[rating]
  if (c.state === 2) {
    if (rating > 1) return later(known ?? DAY)
    return { ...next, state: 3, lapses: c.lapses + 1, due: at + 10 * MINUTE, step: c.then?.[1] }
  }
  if (rating === 4 || (rating === 3 && c.state !== 0)) return later(known ?? c.step ?? DAY)
  return { ...next, state: c.state === 0 ? 1 : c.state, due: at + [1, 6, 10][rating - 1] * MINUTE, step: c.step ?? c.then?.[rating as 1 | 2 | 3] }
}

/** Cards of a folder or note, see StudyScope. */
function within(path?: string) {
  if (!path) return () => true
  const dir = path.replace(/\.md$/, '') + '/'
  return (file: string) => file === path || file.startsWith(dir)
}

/** What there is to learn right now; null = there are no copies. */
export async function localQueue(path?: string): Promise<{ queue: Card[]; stats: ReviewStats } | null> {
  const pack = ready() ? await get<Pack>('meta', 'pack') : undefined
  if (!pack) return null
  const files = new Map(pack.notes.map((n) => [n.id, n.path]))
  const inside = within(path)
  const cards = (await all<OfflineCard>('cards')).filter((c) => !path || inside(files.get(c.note_id) ?? '')).sort((a, b) => a.order - b.order)
  const time = now()
  const begun = (await get<Record<string, number>>('meta', 'fresh'))?.[today()] ?? 0
  const allowed = path ? Infinity : new Date(pack.at + pack.clock).toDateString() === today() ? pack.newToday : pack.newPerDay
  const fresh = cards.filter((c) => c.state === 0).slice(0, Math.max(0, allowed - begun))
  const due = cards.filter((c) => c.state !== 0 && c.due <= time)
  let queue = [...due, ...fresh]
  // nothing else to do: do not make anybody wait for a card that comes back in a few minutes
  if (!queue.length) queue = cards.filter((c) => (c.state === 1 || c.state === 3) && c.due <= time + LEARN_AHEAD).sort((a, b) => a.due - b.due)
  return { queue: queue.slice(0, QUEUE), stats: { due: queue.length - fresh.length, new: fresh.length, total: cards.length, reviewed_today: 0 } }
}

/** Cards whose rating Synapse does not know yet, so it would hand them out again. */
export const unsentRefs = async () => new Set((await outbox.waiting()).flatMap((i) => (i.kind === 'rating' ? [i.ref] : [])))

// ---- reading and writing ----

export async function localTree(): Promise<Tree | null> {
  const pack = ready() ? await get<Pack>('meta', 'pack') : undefined
  if (!pack) return null
  const folders = new Set<string>()
  for (const n of pack.notes) for (let i = n.path.indexOf('/'); i > 0; i = n.path.indexOf('/', i + 1)) folders.add(n.path.slice(0, i))
  return { folders: [...folders].sort(), notes: [...pack.notes].sort((a, b) => b.updated_at - a.updated_at) }
}

export const localNote = async (id: number) => (ready() ? (await get<Text>('texts', id))?.content : undefined)

export const localImage = async (src: string) => (ready() && isUpload(src) ? get<Blob>('images', src) : undefined)

/** How much is on this device. */
export async function contents() {
  const [cards, texts, images] = await Promise.all([keys('cards'), keys('texts'), keys('images')])
  return { cards: cards.length, notes: texts.length, images: images.length }
}

/** Keeps a thought; the answer tells where it went if it could be sent right away. */
export async function keepThought(text: string): Promise<{ id?: number; title: string } | null> {
  const key = outbox.newId()
  await outbox.add({ kind: 'thought', key, vault, at: now(), text })
  if (current().offline) return null
  const sent = outbox.flush().then((done) => done.get(key) ?? null, () => null)
  return Promise.race([sent, new Promise<null>((ok) => setTimeout(() => ok(null), 4000))])
}
