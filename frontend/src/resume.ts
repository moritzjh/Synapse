import type { View } from './App'

/**
 * A phone ends an app that is in the background whenever it needs the memory. What was open is opened again, at the
 * same card, if the interruption was a short one.
 */
const FOR = 30 * 60_000
const VIEW = 'synapse.resume'
const STUDY = 'synapse.resume-study'
const PAGES: View['kind'][] = ['note', 'canvas', 'folder', 'ask', 'review']

function read<T>(key: string): T | undefined {
  try {
    const kept = JSON.parse(localStorage.getItem(key) ?? 'null') as { at: number; what: T } | null
    const age = kept ? Date.now() - kept.at : -1
    return kept && age >= 0 && age < FOR ? kept.what : undefined
  } catch {
    return undefined
  }
}
function write(key: string, what: unknown) {
  try {
    if (what) localStorage.setItem(key, JSON.stringify({ at: Date.now(), what }))
    else localStorage.removeItem(key)
  } catch {
    /* private mode */
  }
}

let open: View | undefined
export const keepView = (view: View) => write(VIEW, (open = PAGES.includes(view.kind) ? view : undefined))
export const lastView = () => read<View>(VIEW)
document.addEventListener('visibilitychange', () => document.hidden && open && keepView(open))

/** How far a round of cards is: what is studied, what was answered, and the card that is on the table. */
export interface Round {
  of: string
  ratings: (1 | 2 | 3 | 4)[]
  card?: number
  revealed: number[]
}
export const keepRound = (round?: Round) => write(STUDY, round)
export const lastRound = (of: string) => {
  const round = read<Round>(STUDY)
  return round?.of === of ? round : undefined
}

export function forgetResume() {
  open = undefined
  write(VIEW, undefined)
  write(STUDY, undefined)
}
