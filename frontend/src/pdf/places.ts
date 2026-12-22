/** Where reading stopped, per PDF and only on this device. */
export interface Place {
  page: number
  /** how far into the page, 0..1 */
  part: number
  zoom: number
}

const PLACES = 'synapse.pdfPlaces'
const DISMISSED = 'synapse.pdfDismissed'
const KEEP = 100

function read<T>(key: string): T[] {
  try {
    const list = JSON.parse(localStorage.getItem(key) ?? '[]')
    return Array.isArray(list) ? list : []
  } catch {
    return []
  }
}
function write(key: string, list: unknown[]) {
  try {
    localStorage.setItem(key, JSON.stringify(list.slice(0, KEEP)))
  } catch {
    /* private mode */
  }
}

const number = (v: unknown, min: number, max: number, otherwise: number) => (typeof v === 'number' && v >= min && v <= max ? v : otherwise)

export function placeIn(pdf: string): Place | null {
  const found = read<[string, Partial<Place>]>(PLACES).find((e) => Array.isArray(e) && e[0] === pdf)?.[1]
  return found ? { page: number(found.page, 1, 100_000, 1), part: number(found.part, 0, 1, 0), zoom: number(found.zoom, 0.5, 4, 1) } : null
}
export function rememberPlace(pdf: string, place: Place) {
  write(PLACES, [[pdf, place], ...read<[string, Place]>(PLACES).filter((e) => e?.[0] !== pdf)])
}

/** The user does not want the highlights of other programs in this PDF. */
export const dismissed = (pdf: string) => read<string>(DISMISSED).includes(pdf)
export const dismiss = (pdf: string) => write(DISMISSED, [pdf, ...read<string>(DISMISSED).filter((p) => p !== pdf)])
