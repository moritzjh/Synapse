import { useSyncExternalStore } from 'react'

/**
 * The menu grows with the notes: exams, questions and the graph appear as soon as there is something in them.
 * What was shown once stays, so nothing jumps around. In the settings everything can be shown from the start.
 */
export type Area = 'exams' | 'ask' | 'graph'

const KEY = 'synapse.areas'
const ALL: Area[] = ['exams', 'ask', 'graph']
const NEEDS = { ask: 3, graph: 5 }

let shown: Area[] = read()
const listeners = new Set<() => void>()

function read(): Area[] {
  try {
    const v = JSON.parse(localStorage.getItem(KEY) ?? '[]')
    return Array.isArray(v) ? ALL.filter((a) => v.includes(a)) : []
  } catch {
    return []
  }
}

function show(areas: Area[]) {
  const next = ALL.filter((a) => shown.includes(a) || areas.includes(a))
  if (next.length === shown.length) return
  shown = next
  try {
    localStorage.setItem(KEY, JSON.stringify(next))
  } catch {
    /* then it is decided anew each time */
  }
  listeners.forEach((l) => l())
}

export const showAllAreas = () => show(ALL)
export const useAreas = () =>
  useSyncExternalStore(
    (l) => {
      listeners.add(l)
      return () => void listeners.delete(l)
    },
    () => shown,
  )

/** Called whenever the numbers change. */
export function growAreas(notes: number, cards: number, exams: number) {
  show([...(cards || exams ? ['exams' as const] : []), ...(notes >= NEEDS.ask ? ['ask' as const] : []), ...(notes >= NEEDS.graph ? ['graph' as const] : [])])
}
export const allAreasShown = (areas: Area[]) => areas.length === ALL.length
