import type { PDFPageProxy } from 'pdfjs-dist'
import type { TextItem } from 'pdfjs-dist/types/src/display/api'
import { ocrApi, type OcrLine } from '../ocr/api'
import type { Item } from './text'

const cache = new WeakMap<PDFPageProxy, Promise<{ items: Item[]; raw: TextItem[] }>>()

/** The text a PDF page has of its own. */
export function pageItems(page: PDFPageProxy) {
  let found = cache.get(page)
  if (!found) {
    found = page.getTextContent().then((content) => {
      const raw = content.items.filter((i): i is TextItem => 'str' in i)
      return { raw, items: raw.map((i) => ({ text: i.str, eol: i.hasEOL })) }
    })
    cache.set(page, found)
  }
  return found
}

export type PageText =
  | { kind: 'text'; items: Item[]; raw: TextItem[] }
  /** a scan: recognised, without readable text, or not looked at yet */
  | { kind: 'scan'; state: 'ok' | 'empty' | 'none'; items: Item[]; lines: OcrLine[] }

/** A page number or a stamp on a scan does not count as text (the server uses the same limit). */
const isScan = (items: Item[]) => items.reduce((n, i) => n + i.text.trim().length, 0) < 20

export async function pageText(pdf: string, page: PDFPageProxy): Promise<PageText> {
  const own = await pageItems(page)
  if (!isScan(own.items)) return { kind: 'text', ...own }
  const { state, lines } = await ocrApi.page(pdf, page.pageNumber).catch(() => ({ state: 'none' as const, lines: [] }))
  return { kind: 'scan', state, lines, items: lines.map((l) => ({ text: l.t, eol: true })) }
}
