import type { Card } from '../api'
import { count, flush, holdBack } from '../offline/outbox'
import { rate } from '../offline/pack'
import { current } from '../offline/state'

/**
 * On a device with copies the last rating is written down at once, but only sent with the next one, or when the app is
 * left. Until then it can be taken back. If the app is closed before, it is sent at the next start like everything
 * else that waits.
 */
let held: { card: Card; undo: () => Promise<void> } | undefined
let writing: Promise<unknown> = Promise.resolve()

export async function hold(card: Card, rating: 1 | 2 | 3 | 4) {
  await writing.catch(() => {})
  held = { card, undo: await rate(card, rating) }
}
export const heldCard = () => held?.card

/** From now on it stays. Waits a moment for Synapse to have it; that may also happen later. */
export async function settle() {
  if (!held) return
  held = undefined
  holdBack()
  if (current().offline) return void count().catch(() => {})
  await Promise.race([flush().catch(() => {}), new Promise((ok) => setTimeout(ok, 1500))])
}

/** The card whose rating never happened, or nothing if it is already on its way. */
export function takeBack(): Card | undefined {
  const was = held
  if (!was) return
  held = undefined
  writing = was.undo()
  return was.card
}

const leaving = () => void settle()
document.addEventListener('visibilitychange', () => document.hidden && leaving())
window.addEventListener('pagehide', leaving)
