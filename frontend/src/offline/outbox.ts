import { all, tx } from './db'
import { change, current } from './state'

/**
 * Ratings and thoughts on their way to Synapse. They are written down here first, with the moment or an id that
 * never changes, and leave only when Synapse has said that it has them. So nothing is lost when the app is closed
 * or an answer does not arrive, and sending twice counts once.
 */
export interface Rating {
  kind: 'rating'
  key: string
  /** The notes they belong to, see offline_id in the backend. Another vault never gets them. */
  vault: string
  ref: string
  at: number
  rating: 1 | 2 | 3 | 4
}
export interface Thought {
  kind: 'thought'
  key: string
  vault: string
  at: number
  text: string
  /** Synapse did not take it; it stays here until it is deleted by hand. */
  refused?: boolean
}
export type Item = Rating | Thought

const CHUNK = 500

/** 32 hex digits. crypto.randomUUID needs https, this does not. */
export const newId = () => [...crypto.getRandomValues(new Uint8Array(16))].map((b) => b.toString(16).padStart(2, '0')).join('')

export const waiting = async () => (await all<Item>('outbox')).sort((a, b) => a.at - b.at)

/** The rating that can still be taken back: written down like the others, but not sent yet. */
let held: string | undefined
export const holdBack = (key?: string) => void (held = key)

export async function count() {
  // without a connection everything waits
  const items = (await waiting()).filter((i) => current().offline || i.key !== held)
  change({ ratings: items.filter((i) => i.kind === 'rating').length, thoughts: items.filter((i) => i.kind === 'thought').length })
  return items.length
}

export async function add(item: Item) {
  await tx(['outbox'], 'readwrite', (s) => void s('outbox').put(item))
  await count()
}

export async function drop(items: Item[]) {
  await tx(['outbox'], 'readwrite', (s) => items.forEach((i) => s('outbox').delete(i.key)))
  await count()
}

interface Answer {
  now: number
  reviews: ('ok' | 'gone' | 'time' | 'bad')[]
  thoughts: { status: 'ok' | 'bad'; id?: number; title?: string }[]
}

/** null = these belong to other notes than the ones Synapse shows at the moment. */
async function deliver(vault: string, reviews: Rating[], thoughts: Thought[]): Promise<Answer | null> {
  const res = await fetch('/api/offline/deliver', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    signal: AbortSignal.timeout?.(20_000),
    body: JSON.stringify({ vault, reviews: reviews.map(({ ref, at, rating }) => ({ ref, at, rating })), thoughts: thoughts.map(({ key, text }) => ({ id: key, text })) }),
  })
  if (res.status === 409) return null
  if (!res.ok) throw new Error(String(res.status))
  const answer: Answer = await res.json()
  if (answer.reviews?.length !== reviews.length || answer.thoughts?.length !== thoughts.length) throw new Error('unexpected answer')
  return answer
}

async function sendRatings(vault: string, items: Rating[]): Promise<void> {
  const answer = await deliver(vault, items, [])
  if (!answer) return
  // The clock of this device was wrong, so the time is worth nothing. Synapse has not counted these: they get
  // a new time once, in the same order, which is written down before they are sent again.
  const wrong = items.filter((_, i) => answer.reviews[i] === 'time')
  await drop(items.filter((i) => !wrong.includes(i)))
  if (!wrong.length) return
  const again = wrong.map((i, n) => ({ ...i, at: answer.now - (wrong.length - n) * 1000 }))
  await tx(['outbox'], 'readwrite', (s) => again.forEach((i) => s('outbox').put(i)))
  const second = await deliver(vault, again, [])
  if (second) await drop(again.filter((_, i) => second.reviews[i] !== 'time'))
}

/** What became of the thoughts that were just delivered, by key. */
export type Delivered = Map<string, { id?: number; title: string }>

async function run(): Promise<Delivered> {
  const done: Delivered = new Map()
  const items = (await waiting()).filter((i) => i.key !== held)
  for (const vault of new Set(items.map((i) => i.vault))) {
    const mine = items.filter((i) => i.vault === vault)
    const ratings = mine.filter((i) => i.kind === 'rating')
    for (let i = 0; i < ratings.length; i += CHUNK) await sendRatings(vault, ratings.slice(i, i + CHUNK))
    // one by one: if one of them causes trouble, the others still get through
    for (const thought of mine.filter((i) => i.kind === 'thought' && !i.refused) as Thought[]) {
      const answer = await deliver(vault, [], [thought])
      if (!answer) break
      const { status, id, title } = answer.thoughts[0]
      if (status === 'ok') {
        await drop([thought])
        done.set(thought.key, { id, title: title ?? '' })
      } else await add({ ...thought, refused: true })
    }
  }
  return done
}

let running: Promise<Delivered> | undefined
let next: Promise<Delivered> | undefined

/** Sends what is waiting. Something added while it is already sending goes with a second round. */
export function flush(): Promise<Delivered> {
  if (running) {
    next ??= running.then(() => undefined, () => undefined).then(() => ((next = undefined), flush()))
    return next
  }
  running = run().finally(() => (running = undefined))
  return running
}
