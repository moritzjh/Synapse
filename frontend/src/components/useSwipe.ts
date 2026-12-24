import { useEffect, useRef, type RefObject } from 'react'

const EDGE = 28 // there the phone itself has "back"

/** Swiping a card with a finger: to the left or to the right. The card shows with data-swipe what will happen. */
export function useSwipe(ref: RefObject<HTMLElement | null>, on: boolean, done: (right: boolean) => void) {
  const run = useRef(done)
  run.current = done
  useEffect(() => {
    const el = ref.current
    if (!el || !on) return
    let start: { id: number; x: number; y: number } | null = null
    let dx = 0
    let moving = false
    const reset = () => {
      start = null
      moving = false
      dx = 0
      el.classList.remove('swiping')
      el.removeAttribute('data-swipe')
      el.style.transform = ''
    }
    const enough = () => Math.abs(dx) > Math.min(110, el.offsetWidth * 0.3)
    /** A wide formula or table scrolls sideways by itself. */
    const scrolls = (x: Element | null): boolean => !!x && x !== el && ((x.scrollWidth > x.clientWidth + 2 && /auto|scroll/.test(getComputedStyle(x).overflowX) && x.clientWidth > 0) || scrolls(x.parentElement))
    // The parts that scroll need to be told, too: up and down is for the browser, sideways is for us.
    const parts = [...el.querySelectorAll<HTMLElement>('.face, .fc-body')].filter((x) => x.scrollWidth <= x.clientWidth + 2)
    for (const x of parts) x.style.touchAction = 'pan-y'
    const down = (e: PointerEvent) => {
      if (start) return reset() // a second finger
      if (e.pointerType === 'mouse' || e.clientX < EDGE || e.clientX > window.innerWidth - EDGE || scrolls(e.target as Element)) return
      start = { id: e.pointerId, x: e.clientX, y: e.clientY }
    }
    const move = (e: PointerEvent) => {
      if (e.pointerId !== start?.id) return
      dx = e.clientX - start.x
      if (!moving) {
        if (Math.abs(dx) < 12 || Math.abs(dx) < Math.abs(e.clientY - start.y) * 1.5) return
        moving = true
        el.setPointerCapture(e.pointerId)
        el.classList.add('swiping')
      }
      el.style.transform = `translateX(${dx}px) rotate(${dx / 40}deg)`
      if (enough()) el.setAttribute('data-swipe', dx > 0 ? 'right' : 'left')
      else el.removeAttribute('data-swipe')
    }
    const up = (e: PointerEvent) => {
      if (e.pointerId !== start?.id) return
      const right = dx > 0
      const yes = moving && enough()
      reset()
      if (yes) run.current(right)
    }
    // Otherwise the browser takes it for the start of scrolling and swallows the next tap.
    const mine = (e: TouchEvent) => moving && e.cancelable && e.preventDefault()
    el.addEventListener('touchmove', mine, { passive: false })
    el.addEventListener('pointerdown', down)
    el.addEventListener('pointermove', move)
    el.addEventListener('pointerup', up)
    el.addEventListener('pointercancel', reset)
    return () => {
      reset()
      for (const x of parts) x.style.touchAction = ''
      el.removeEventListener('touchmove', mine)
      el.removeEventListener('pointerdown', down)
      el.removeEventListener('pointermove', move)
      el.removeEventListener('pointerup', up)
      el.removeEventListener('pointercancel', reset)
    }
  }, [ref, on])
}
