import { lang, t } from '../i18n'

export const COLORS = ['yellow', 'green', 'blue', 'red'] as const
export type Color = (typeof COLORS)[number]
export const colorName = (c: Color) => ({ yellow: t('Gelb'), green: t('Grün'), blue: t('Blau'), red: t('Rot') })[c]
export const toColor = (c: string | null | undefined): Color => (COLORS as readonly string[]).includes(c ?? '') ? (c as Color) : 'yellow'

/** A marked place: page and "first item, character, last item, character" in its text. */
export interface Place {
  page: number
  selection: string
}

export interface Highlight extends Place {
  color: Color
  text: string
  comment: string
  /** flashcards below it in the note */
  cards: number
}

export interface Highlights {
  /** the note they are kept in, 0 = none yet */
  note_id: number
  /** what the PDF is called */
  title?: string
  items: Highlight[]
}

export const samePlace = (a: Place, b: Place) => a.page === b.page && a.selection === b.selection

async function request<T>(method: string, path: string, body?: unknown): Promise<T> {
  const res = await fetch(`/api/pdf${path}`, {
    method,
    headers: body === undefined ? undefined : { 'Content-Type': 'application/json' },
    body: body === undefined ? undefined : JSON.stringify(body),
  }).catch(() => {
    throw new Error(t('Synapse ist nicht erreichbar.'))
  })
  if (!res.ok) throw new Error((await res.json().catch(() => ({}))).error ?? res.statusText)
  return res.json()
}

type NewHighlight = Place & { text: string; color?: Color; comment?: string }

export const pdfApi = {
  list: (pdf: string) => request<Highlights>('GET', `/highlights?pdf=${encodeURIComponent(pdf)}`),
  add: (pdf: string, items: NewHighlight[]) => request<Highlights>('POST', '/highlights', { pdf, lang, items }),
  change: (pdf: string, { page, selection }: Place, what: { color: Color; comment?: string }) => request<Highlights>('PUT', '/highlights', { pdf, page, selection, ...what }),
  remove: (pdf: string, { page, selection }: Place) => request<Highlights>('POST', '/highlights/remove', { pdf, page, selection }),
  /** a quote, or cards (Markdown) with a link to the place; note 0 = the note with the highlights */
  insert: (pdf: string, note_id: number, { page, selection, text, color }: NewHighlight, cards?: string) =>
    request<{ note_id: number }>('POST', '/insert', { pdf, lang, note_id, page, selection, text, color, cards }),
}
