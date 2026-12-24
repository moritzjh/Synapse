import { useEffect, useRef } from 'react'

/** For the box of a dialog: it gets the focus if nothing in it has it, and closing gives it back to where it was. */
export function useDialog<T extends HTMLElement = HTMLDivElement>() {
  // while the first picture of it is made the focus is still outside; a field with autoFocus takes it right after
  const before = useRef(document.activeElement as HTMLElement | null)
  const box = useRef<T>(null)
  useEffect(() => {
    const el = box.current
    const from = before.current
    if (el && !el.contains(document.activeElement)) {
      el.tabIndex = -1
      el.focus({ preventScroll: true })
    }
    return () => {
      const now = document.activeElement
      if (from?.isConnected && (!now || now === document.body)) from.focus({ preventScroll: true })
    }
  }, [])
  return box
}
