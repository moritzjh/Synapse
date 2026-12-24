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

/** A tablet: the layout of a big screen, made for fingers. */
export const useTablet = () => useMedia('(pointer: coarse) and (min-width: 721px) and (min-height: 501px)')
/** Fingers, not a mouse: phones and tablets. */
const TOUCH = '(pointer: coarse)'
export const useTouch = () => useMedia(TOUCH)
export const isTouch = () => window.matchMedia(TOUCH).matches
