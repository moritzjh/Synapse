import { useEffect, useRef, type RefObject } from 'react'

const visible = (e: HTMLElement) => e.getClientRects().length > 0

/**
 * Keys for a menu that is open: arrows, Home, End and first letters move, Escape and Tab close. The first entry has the
 * focus, and closing gives it back to where it was, unless the chosen entry put it somewhere else.
 */
export function useMenu(box: RefObject<HTMLElement | null>, close: () => void, on = true) {
  const run = useRef(close)
  run.current = close
  useEffect(() => {
    if (!on) return
    const menu = box.current
    const before = document.activeElement as HTMLElement | null
    const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role^=menuitem]:not(:disabled)') ?? [])].filter(visible)
    items()[0]?.focus({ preventScroll: true })
    const key = (e: KeyboardEvent) => {
      const all = items()
      const at = all.indexOf(document.activeElement as HTMLElement)
      let to = -1
      if (e.key === 'ArrowDown') to = (at + 1) % all.length
      else if (e.key === 'ArrowUp') to = (Math.max(at, 0) - 1 + all.length) % all.length
      else if (e.key === 'Home') to = 0
      else if (e.key === 'End') to = all.length - 1
      else if (e.key === 'Escape' || e.key === 'Tab') run.current()
      else if (e.key.length === 1 && e.key !== ' ' && !e.ctrlKey && !e.metaKey && !e.altKey) {
        const next = [...all.slice(at + 1), ...all.slice(0, at + 1)].find((x) => x.textContent?.trim().toLowerCase().startsWith(e.key.toLowerCase()))
        to = next ? all.indexOf(next) : at
      } else return
      e.preventDefault()
      e.stopPropagation()
      all[to]?.focus()
    }
    window.addEventListener('keydown', key, true)
    return () => {
      window.removeEventListener('keydown', key, true)
      const now = document.activeElement
      if (before?.isConnected && (!now || now === document.body || menu?.contains(now))) before.focus({ preventScroll: true })
    }
  }, [on, box])
}
