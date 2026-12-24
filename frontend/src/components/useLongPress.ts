import { useRef, type TouchEvent } from 'react'

const HOLD = 500
const MOVED = 10

/** Holding a finger on something opens its menu. Safari on the iPhone has no "contextmenu" event for that. */
export function useLongPress(run: (x: number, y: number) => void) {
  const timer = useRef(0)
  const from = useRef({ x: 0, y: 0 })
  const ran = useRef(false)
  const stop = () => clearTimeout(timer.current)
  return {
    onTouchStart: (e: TouchEvent) => {
      stop()
      ran.current = false
      if (e.touches.length > 1) return
      const { clientX: x, clientY: y } = e.touches[0]
      from.current = { x, y }
      timer.current = window.setTimeout(() => {
        ran.current = true
        run(x, y)
      }, HOLD)
    },
    onTouchMove: (e: TouchEvent) => {
      if (Math.hypot(e.touches[0].clientX - from.current.x, e.touches[0].clientY - from.current.y) > MOVED) stop()
    },
    onTouchEnd: (e: TouchEvent) => {
      stop()
      if (ran.current) e.preventDefault() // lifting the finger is not a tap
    },
    onTouchCancel: stop,
  }
}
