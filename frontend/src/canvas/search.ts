import { useEffect, useState } from 'react'
import { canvasApi } from './api'

export interface CanvasHit {
  path: string
  title: string
  snippet: string
}

/** Canvases with the words in their name or on their cards. */
export function useCanvasSearch(query: string): CanvasHit[] {
  const [hits, setHits] = useState<CanvasHit[]>([])
  useEffect(() => {
    if (!query.trim()) return setHits([])
    let gone = false
    const timer = setTimeout(() => canvasApi.search(query).then((h) => !gone && setHits(h)).catch(() => {}), 150)
    return () => {
      gone = true
      clearTimeout(timer)
    }
  }, [query])
  return hits
}
