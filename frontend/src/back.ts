import { useEffect, useRef } from 'react'
import { isPhone } from './useMedia'

/**
 * "Back" on a phone: first it closes what lies over the page (dialogs, menus, forms), then it leaves the page.
 * The browser needs one entry in its history for each of them. An entry that is left over because something was closed
 * by hand stays until the next step uses it, so there may be more entries than needed, never fewer.
 */
interface Layer {
  close: () => void
}
const layers: Layer[] = []
let pages = 0
let leave = () => {}

const entry = () => Number((history.state as { page?: number } | null)?.page) || 0
let last = entry()
const fill = () => {
  while (entry() < pages + layers.length) history.pushState({ page: entry() + 1 }, '')
  last = entry()
}

// Not only on a phone layout: a phone held sideways may be a wide screen, and the entries are there.
window.addEventListener('popstate', () => {
  const steps = last - entry()
  if (steps < 0) return history.go(steps) // "forward": what was there is not kept
  if (!steps) return
  last = entry()
  if (!layers.length && !pages) return history.back() // only entries that were left over: go on, out of the app
  const over = layers.slice(-steps)
  for (const layer of over.reverse()) layer.close()
  for (let i = over.length; i < steps && pages; i++) leave() // several at once: chosen from the list of the browser
  setTimeout(fill, 50) // some do not close, for example in the middle of an import
})

/** How many pages there are to go back to, and how to do it. */
export const setPages = (n: number) => {
  pages = n
  fill()
}
export const onLeave = (run: () => void) => void (leave = run)
export const canGoBack = () => pages + layers.length > 0

/** While `on`, going back calls `close` and stays on the page. */
export function useBack(close: () => void, on = true) {
  const run = useRef(close)
  run.current = close
  useEffect(() => {
    if (!on || !isPhone()) return
    const layer = { close: () => run.current() }
    layers.push(layer)
    fill()
    return () => void layers.splice(layers.indexOf(layer), 1)
  }, [on])
}
