import type { PDFDocumentProxy, PDFPageProxy } from 'pdfjs-dist'
import { pageItems } from './page'
import type { Color, Place } from './api'
import { textBetween, type Range4 } from './text'

/** A highlight that another program has written into the PDF. */
export type Found = Place & { text: string; color: Color; comment: string }

const KINDS = ['Highlight', 'Underline', 'Squiggly', 'StrikeOut']
const MAX = 2000

function nearestColor(rgb: unknown): Color {
  if (!rgb || typeof rgb !== 'object' || !('length' in rgb)) return 'yellow'
  const [r, g, b] = Array.from(rgb as ArrayLike<number>)
  const max = Math.max(r, g, b)
  const range = max - Math.min(r, g, b)
  if (!(range > 20)) return 'yellow'
  const hue = 60 * (max === r ? ((g - b) / range + 6) % 6 : max === g ? (b - r) / range + 2 : (r - g) / range + 4)
  return hue < 35 || hue >= 280 ? 'red' : hue < 75 ? 'yellow' : hue < 170 ? 'green' : 'blue'
}

/** The text below the marked corners. Only pages with text of their own. */
async function placeOf(page: PDFPageProxy, quads: ArrayLike<number>): Promise<{ range: Range4; text: string } | null> {
  const { items, raw } = await pageItems(page)
  let first: [number, number] | null = null
  let last: [number, number] | null = null
  for (let q = 0; q + 7 < quads.length; q += 8) {
    const xs = [quads[q], quads[q + 2], quads[q + 4], quads[q + 6]]
    const ys = [quads[q + 1], quads[q + 3], quads[q + 5], quads[q + 7]]
    const [left, right, bottom, top] = [Math.min(...xs), Math.max(...xs), Math.min(...ys), Math.max(...ys)]
    raw.forEach((item, i) => {
      if (!item.str.trim() || !(item.width > 0)) return
      const [a, b, c, d, x, y] = item.transform as number[]
      const size = Math.hypot(c, d) || Math.hypot(a, b)
      if (Math.abs(b) > Math.abs(a)) return // sideways text
      const middle = y + size * 0.3
      if (middle < bottom || middle > top || x + item.width <= left || x >= right) return
      const n = item.str.length
      let from = Math.max(0, Math.round(((left - x) / item.width) * n))
      let to = Math.min(n, Math.round(((right - x) / item.width) * n))
      // letters have different widths: a word that is half inside belongs to it
      while (from > 0 && from < n && /[\p{L}\p{N}]/u.test(item.str[from - 1]) && /[\p{L}\p{N}]/u.test(item.str[from])) from--
      while (to > 0 && to < n && /[\p{L}\p{N}]/u.test(item.str[to - 1]) && /[\p{L}\p{N}]/u.test(item.str[to])) to++
      if (from >= to) return
      if (!first || i < first[0] || (i === first[0] && from < first[1])) first = [i, from]
      if (!last || i > last[0] || (i === last[0] && to > last[1])) last = [i, to]
    })
  }
  if (!first || !last) return null
  const range: Range4 = [...(first as [number, number]), ...(last as [number, number])]
  return { range, text: textBetween(items, range) }
}

/** Looks through all pages, a few at a time so that reading stays smooth. */
export async function findExisting(doc: PDFDocumentProxy, gone: () => boolean): Promise<Found[]> {
  const out: Found[] = []
  for (let p = 1; p <= doc.numPages && out.length < MAX; p++) {
    if (p % 10 === 0) await new Promise((r) => setTimeout(r, 30))
    if (gone()) return []
    const page = await doc.getPage(p)
    for (const a of await page.getAnnotations()) {
      if (!KINDS.includes(a.subtype) || !a.quadPoints?.length || out.length >= MAX) continue
      const place = await placeOf(page, a.quadPoints)
      if (!place?.text) continue
      out.push({
        page: p,
        selection: place.range.join(','),
        text: place.text.slice(0, 4000),
        color: nearestColor(a.color),
        comment: typeof a.contentsObj?.str === 'string' && a.contentsObj.str.trim() !== place.text ? a.contentsObj.str.trim().slice(0, 4000) : '',
      })
    }
  }
  return out
}
