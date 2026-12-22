import { cardApi, request, type Card } from '../api'

export const DAY = 86_400_000

/** How well a card is known, as the scheduler (FSRS) counts it. Times in ms. */
export interface Progress {
  state: 1 | 2 | 3
  stability: number
  difficulty: number
  due: number
  last_review: number
  reps: number
  lapses: number
}

/** Difficulty from the ease of Anki's older scheduler, the way Anki itself converts it when FSRS is switched on. */
export function sm2Difficulty(factor: number, stability: number) {
  const ease = (factor > 0 ? factor : 2500) / 1000
  const d = 11 - (ease - 1) / (Math.exp(1.54575) * stability ** -0.1192 * (Math.exp(0.1 * 1.01925) - 1))
  return Math.min(10, Math.max(1, d))
}

export interface Learned {
  kind: 'basic' | 'reverse' | 'cloze'
  front: string
  progress?: (Progress | undefined)[]
}

/** The question as Synapse keeps it, without spaces, so that both sides can be compared. */
const plain = (s: string) => s.replace(/\uE000([^\uE001]*)\uE001/g, '$$$1$$').replace(/\s+/g, '')

/** Hands the progress to the cards that were made from a note. Returns how many of them go on where they were. */
export async function applyProgress(noteId: number, learned: Learned[]): Promise<number> {
  if (!learned.some((l) => l.progress?.some(Boolean))) return 0
  const cards = await cardApi.noteCards(noteId)
  const by = new Map<string, Card>()
  for (const c of cards) {
    const front = c.kind === 'reverse' ? (c.data.back ?? '') : c.front
    const key = `${c.kind}:${plain(front)}`
    if (!by.has(key)) by.set(key, c)
  }
  const out: (Progress & { id: number })[] = []
  const give = (kind: string, front: string, p?: Progress) => {
    const card = p && by.get(`${kind}:${plain(front)}`)
    if (card) out.push({ id: card.id, ...p })
  }
  for (const l of learned) {
    if (l.kind === 'cloze') give('cloze', l.front.replace(/\{\{.*?\}\}/gs, '[…]'), l.progress?.[0])
    else {
      give('basic', l.front, l.progress?.[0])
      if (l.kind === 'reverse') give('reverse', l.front, l.progress?.[1])
    }
  }
  if (!out.length) return 0
  return (await request<{ updated: number }>('/cards/progress', { method: 'POST', body: JSON.stringify({ cards: out }) })).updated
}
