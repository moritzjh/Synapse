import type { Card } from '../api'

/**
 * The last rating is not sent before the next one, or before the app is left. Until then it can be taken back as if
 * nothing had happened, also without a connection.
 */
interface Held {
  card: Card
  send: () => Promise<void>
}
let held: Held | null = null
let sending: Promise<void> | undefined

export const hold = (card: Card, send: () => Promise<void>) => void (held = { card, send })
export const heldCard = () => held?.card

/** Sends it. When that fails it is still held. */
export function settle(): Promise<void> {
  if (sending || !held) return sending ?? Promise.resolve()
  const item = held
  sending = item.send().then(() => void (held === item && (held = null))).finally(() => (sending = undefined))
  return sending
}

/** The card whose rating never happened, or nothing if it is already on its way. */
export function takeBack(): Card | undefined {
  if (sending) return
  const card = held?.card
  held = null
  return card
}

const leaving = () => void settle().catch(() => {})
document.addEventListener('visibilitychange', () => document.hidden && leaving())
window.addEventListener('pagehide', leaving)
