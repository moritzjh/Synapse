/**
 * The text of a PDF page as a list of items: the pieces pdf.js finds, or the recognised lines of a scan.
 * A place in it is "item, character, item, character", which is how Obsidian writes it into links, too.
 */

export interface Item {
  text: string
  /** a line ends after it */
  eol: boolean
}

export type Range4 = [number, number, number, number]

export function parseSelection(s: string | null | undefined): Range4 | null {
  const m = /^(\d{1,6}),(\d{1,6}),(\d{1,6}),(\d{1,6})$/.exec(s ?? '')
  return m && [Number(m[1]), Number(m[2]), Number(m[3]), Number(m[4])]
}

/** What is between two places, lines joined and words at line ends put together again. */
export function textBetween(items: Item[], [i0, c0, i1, c1]: Range4): string {
  let out = ''
  for (let i = i0; i <= Math.min(i1, items.length - 1); i++) {
    const piece = items[i].text.slice(i === i0 ? c0 : 0, i === i1 ? c1 : undefined)
    if (/\p{L}[-\u2010\u00ad]\n$/u.test(out) && /^\p{Ll}/u.test(piece)) out = out.slice(0, -2)
    out += piece + (items[i].eol && i < i1 ? '\n' : '')
  }
  return out.replace(/\s+/g, ' ').trim()
}

/** Letters and digits only, each with the place it comes from: found again across line breaks and hyphens. */
export interface Searchable {
  letters: string
  at: [item: number, char: number][]
}

export function searchable(items: Item[]): Searchable {
  let letters = ''
  const at: [number, number][] = []
  items.forEach((item, i) => {
    let char = 0
    for (const c of item.text) {
      const low = c.toLowerCase()
      if (/^[\p{L}\p{N}]/u.test(low)) {
        letters += low
        for (let k = 0; k < low.length; k++) at.push([i, char])
      }
      char += c.length
    }
  })
  return { letters, at }
}

/** Every place where the text occurs. */
export function findAll(page: Searchable, text: string, max = 500): Range4[] {
  const wanted = searchable([{ text, eol: false }]).letters
  const out: Range4[] = []
  if (!wanted) return out
  for (let p = page.letters.indexOf(wanted); p >= 0 && out.length < max; p = page.letters.indexOf(wanted, p + wanted.length)) {
    const [i1, c1] = page.at[p + wanted.length - 1]
    out.push([...page.at[p], i1, c1 + 1])
  }
  return out
}

/** Finds a quote again even if only its beginning is still the same. */
export function findQuote(page: Searchable, text: string): Range4 | null {
  const whole = findAll(page, text, 1)[0]
  if (whole) return whole
  const letters = searchable([{ text, eol: false }]).letters
  return letters.length > 40 ? (findAll(page, letters.slice(0, 40), 1)[0] ?? null) : null
}

// ---- on screen ----

/** A text node on the page and which part of which item it shows. */
export interface Piece {
  node: Text
  item: number
  offset: number
}

export interface Box {
  left: number
  top: number
  width: number
  height: number
}

/** Where a place is on the page, as fractions of its size; one box per line. */
export function boxesOf(pieces: Piece[], [i0, c0, i1, c1]: Range4, page: DOMRect): Box[] {
  const boxes: Box[] = []
  const range = document.createRange()
  for (const { node, item, offset } of pieces) {
    if (item < i0 || item > i1) continue
    const from = item === i0 ? Math.max(0, c0 - offset) : 0
    const to = item === i1 ? Math.min(node.length, c1 - offset) : node.length
    if (from >= to) continue
    range.setStart(node, from)
    range.setEnd(node, to)
    for (const r of range.getClientRects()) {
      if (r.width < 0.5 || r.height < 0.5) continue
      const b = { left: (r.left - page.left) / page.width, top: (r.top - page.top) / page.height, width: r.width / page.width, height: r.height / page.height }
      const last = boxes[boxes.length - 1]
      // not on a page that was scanned at an angle: one box around the line would cover its neighbours
      const sameLine = last && Math.abs(last.top + last.height / 2 - b.top - b.height / 2) < Math.min(last.height, b.height) * 0.08
      if (sameLine && b.left >= last.left && b.left - last.left - last.width < b.height) {
        const top = Math.min(last.top, b.top)
        last.height = Math.max(last.top + last.height, b.top + b.height) - top
        last.top = top
        last.width = Math.max(last.width, b.left + b.width - last.left)
      } else boxes.push(b)
    }
  }
  return boxes
}

/** The part of this page that is selected, null if nothing is. */
export function selectedRange(pieces: Piece[], selection: Range): Range4 | null {
  let first: [number, number] | null = null
  let last: [number, number] | null = null
  for (const { node, item, offset } of pieces) {
    if (!selection.intersectsNode(node)) continue
    const from = selection.startContainer === node ? selection.startOffset : 0
    const to = selection.endContainer === node ? selection.endOffset : node.length
    if (from >= to || !node.data.slice(from, to).trim()) continue
    first ??= [item, offset + from]
    last = [item, offset + to]
  }
  return first && last && [...first, ...last]
}
