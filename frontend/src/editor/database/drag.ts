import { useCallback, useEffect, useRef, useState } from 'react'

/** Where a dragged entry would land: `to` is the data-drop of a column or day, `before` the entry it goes in front of. */
export interface Target {
  to: string
  before: string | null
}
interface State {
  row: string
  target: Target | null
}

const HOLD_MS = 280 // touch: hold this long to pick up, so that swiping still scrolls
const EDGE = 48 // px from the edge where the surroundings start to scroll

/**
 * Dragging entries with mouse, pen or finger. Built on pointer events, because the drag and drop of the
 * browser does not exist on touch screens. Entries carry data-row, places to drop them data-drop.
 */
export function useRowDrag(onDrop: (row: string, target: Target) => void) {
  const [state, setState] = useState<State | null>(null)
  const drop = useRef(onDrop)
  drop.current = onDrop
  const stop = useRef<(() => void) | null>(null)
  useEffect(() => () => stop.current?.(), [])

  const onPointerDown = useCallback((e: React.PointerEvent<HTMLElement>) => {
    if (e.button !== 0 || !e.isPrimary || (e.target as HTMLElement).closest('input, a')) return
    stop.current?.()
    const card = e.currentTarget
    const row = card.dataset.row!
    const root = card.closest<HTMLElement>('[data-drag-root]')!
    const touch = e.pointerType === 'touch'
    const start = { x: e.clientX, y: e.clientY }
    const at = { ...start }
    let ghost: HTMLElement | null = null
    let target: Target | null = null
    let frame = 0

    const find = () => {
      const el = document.elementFromPoint(at.x, at.y)
      const zone = el?.closest<HTMLElement>('[data-drop]')
      if (!zone || !root.contains(zone)) return null
      const rows = [...zone.querySelectorAll<HTMLElement>('[data-row]')].filter((r) => r.dataset.row !== row)
      const next = rows.find((r) => {
        const b = r.getBoundingClientRect()
        return at.y < b.top + b.height / 2
      })
      return { to: zone.dataset.drop!, before: next?.dataset.row ?? null }
    }
    const show = () => {
      const next = find()
      if (next?.to === target?.to && next?.before === target?.before) return
      target = next
      setState({ row, target })
    }
    // Scrolls the board sideways and the page up or down while the pointer rests near an edge.
    const scroll = () => {
      for (let el = root as HTMLElement | null; el; el = el.parentElement) {
        const b = el.getBoundingClientRect()
        const pull = (p: number, lo: number, hi: number) => (p < lo + EDGE ? -1 : p > hi - EDGE ? 1 : 0)
        const css = getComputedStyle(el)
        if (el === root && el.scrollWidth > el.clientWidth && /auto|scroll/.test(css.overflowX)) el.scrollLeft += 9 * pull(at.x, Math.max(0, b.left), Math.min(innerWidth, b.right))
        if (el.scrollHeight > el.clientHeight && /auto|scroll/.test(css.overflowY)) el.scrollTop += 9 * pull(at.y, Math.max(0, b.top), Math.min(innerHeight, b.bottom))
      }
      show()
      frame = requestAnimationFrame(scroll)
    }
    const begin = () => {
      const b = card.getBoundingClientRect()
      ghost = card.cloneNode(true) as HTMLElement
      ghost.removeAttribute('data-row')
      ghost.classList.add('db-ghost')
      ghost.style.width = b.width + 'px'
      ghost.style.left = b.left - start.x + 'px'
      ghost.style.top = b.top - start.y + 'px'
      document.body.append(ghost)
      document.body.classList.add('db-dragging')
      getSelection()?.removeAllRanges()
      move()
      setState({ row, target: null })
      frame = requestAnimationFrame(scroll)
    }
    const move = () => {
      if (ghost) ghost.style.transform = `translate(${at.x}px, ${at.y}px) rotate(1.5deg)`
    }
    const timer = touch ? setTimeout(begin, HOLD_MS) : undefined

    const onMove = (ev: PointerEvent) => {
      if (ev.pointerId !== e.pointerId) return
      at.x = ev.clientX
      at.y = ev.clientY
      const far = Math.hypot(at.x - start.x, at.y - start.y)
      if (!ghost && touch && far > 8) return end() // a swipe
      if (!ghost && !touch && far > 5) begin()
      if (ghost) {
        ev.preventDefault()
        move()
      }
    }
    const onUp = (ev: PointerEvent) => {
      if (ev.pointerId !== e.pointerId) return
      const dropped = ghost && find()
      if (ghost) {
        // the click that follows would open the entry
        const swallow = (c: MouseEvent) => {
          c.stopPropagation()
          c.preventDefault()
        }
        window.addEventListener('click', swallow, { capture: true, once: true })
        setTimeout(() => window.removeEventListener('click', swallow, true), 50)
      }
      end()
      if (dropped) drop.current(row, dropped)
    }
    const onKey = (ev: KeyboardEvent) => {
      if (ev.key !== 'Escape' || !ghost) return
      ev.stopPropagation()
      end()
    }
    const hold = (ev: Event) => ghost && ev.preventDefault() // no scrolling, no long-press menu
    // the editor would start to drag the whole database block
    const noNative = (ev: Event) => {
      ev.preventDefault()
      ev.stopPropagation()
    }
    const end = () => {
      clearTimeout(timer)
      cancelAnimationFrame(frame)
      ghost?.remove()
      ghost = null
      document.body.classList.remove('db-dragging')
      window.removeEventListener('pointermove', onMove)
      window.removeEventListener('pointerup', onUp)
      window.removeEventListener('pointercancel', end)
      window.removeEventListener('keydown', onKey, true)
      document.removeEventListener('dragstart', noNative, true)
      document.removeEventListener('touchmove', hold)
      document.removeEventListener('contextmenu', hold)
      stop.current = null
      setState(null)
    }
    window.addEventListener('pointermove', onMove)
    window.addEventListener('pointerup', onUp)
    window.addEventListener('pointercancel', end)
    window.addEventListener('keydown', onKey, true)
    document.addEventListener('dragstart', noNative, true)
    document.addEventListener('touchmove', hold, { passive: false })
    document.addEventListener('contextmenu', hold)
    stop.current = end
  }, [])

  return { dragging: state?.row ?? null, target: state?.target ?? null, onPointerDown }
}

/** After an entry was moved with the keyboard it is a new element: gives it the focus back. */
export function useKeepFocus(root: React.RefObject<HTMLElement | null>) {
  const wanted = useRef<string | null>(null)
  useEffect(() => {
    if (!wanted.current) return
    root.current?.querySelector<HTMLElement>(`[data-row="${CSS.escape(wanted.current)}"]`)?.focus()
    wanted.current = null
  })
  return (row: string) => void (wanted.current = row)
}
