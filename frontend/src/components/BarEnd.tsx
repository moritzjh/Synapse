import { useEffect, useState, type ReactNode } from 'react'
import { createPortal } from 'react-dom'

/** Puts something at the right end of the bar at the top of a phone. Shows nothing where there is no such bar. */
export default function BarEnd({ children }: { children: ReactNode }) {
  const [place, setPlace] = useState<HTMLElement | null>(null)
  useEffect(() => setPlace(document.getElementById('bar-end')), [])
  return place && createPortal(children, place)
}
