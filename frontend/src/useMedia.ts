import { useEffect, useState } from 'react'

/** Whether a CSS media query matches, kept up to date. */
export function useMedia(query: string) {
  const [on, setOn] = useState(() => window.matchMedia(query).matches)
  useEffect(() => {
    const mq = window.matchMedia(query)
    const change = () => setOn(mq.matches)
    change()
    mq.addEventListener('change', change)
    return () => mq.removeEventListener('change', change)
  }, [query])
  return on
}

/** A phone, also one that is held sideways. */
export const PHONE = '(max-width: 720px), (max-height: 500px) and (pointer: coarse)'
export const isPhone = () => window.matchMedia(PHONE).matches
export const usePhone = () => useMedia(PHONE)
