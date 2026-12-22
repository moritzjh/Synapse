/**
 * PDF → Markdown with pdf.js: text lines are grouped by position, larger
 * fonts become headings, bullets become lists, hyphenation at line ends is
 * undone and repeated headers/footers and page numbers are dropped.
 * Scanned PDFs have no text to import; for them there is the text recognition (ocr/).
 */
import * as pdfjs from 'pdfjs-dist'
import type { PDFPageProxy } from 'pdfjs-dist'
import { t } from '../i18n'
import workerUrl from 'pdfjs-dist/build/pdf.worker.min.mjs?url'
import jbig2 from 'pdfjs-dist/wasm/jbig2.wasm?url'
import openjpeg from 'pdfjs-dist/wasm/openjpeg.wasm?url'

pdfjs.GlobalWorkerOptions.workerSrc = workerUrl

interface Line {
  text: string
  size: number
  y: number
  page: number
  gapBefore: number
}

const BULLET = /^([•◦▪▫‣∙·●○■□–—*-])\s*/

export interface Row {
  text: string
  size: number
  y: number
  /** left and right edge */
  x0: number
  x: number
}

/** The lines of a page from top to bottom: text items with the same baseline belong together. */
export async function pageRows(page: PDFPageProxy): Promise<Row[]> {
  const content = await page.getTextContent()
  const rows: Row[] = []
  for (const item of content.items) {
    if (!('str' in item) || !item.str) continue
    const [, , , d, x, y] = item.transform as number[]
    const size = Math.abs(d) || Math.abs((item.transform as number[])[0])
    const row = rows.find((r) => Math.abs(r.y - y) < size * 0.4)
    if (row) {
      const gap = x - row.x
      row.text += gap > size * 0.15 && !row.text.endsWith(' ') && !item.str.startsWith(' ') ? ' ' + item.str : item.str
      row.x = x + (item.width ?? 0)
      row.x0 = Math.min(row.x0, x)
      row.size = Math.max(row.size, size)
    } else rows.push({ y, x0: x, x: x + (item.width ?? 0), size, text: item.str })
  }
  return rows.sort((a, b) => b.y - a.y)
}

/** Decoders for pictures that scanners like to use. pdf.js asks for them by file name. */
class Decoders {
  async fetch({ filename }: { filename: string }): Promise<Uint8Array> {
    const url = { 'jbig2.wasm': jbig2, 'openjpeg.wasm': openjpeg }[filename]
    const res = url ? await fetch(url) : null
    if (!res?.ok) throw new Error(`not available: ${filename}`)
    return new Uint8Array(await res.arrayBuffer())
  }
}

export const openPdfFile = (data: ArrayBuffer) =>
  pdfjs.getDocument({ data: new Uint8Array(data), wasmUrl: '/', BinaryDataFactory: Decoders, useWorkerFetch: false }).promise

export async function pdfToMarkdown(data: ArrayBuffer, onPage?: (done: number, total: number) => void): Promise<{ markdown: string; pages: number }> {
  const doc = await openPdfFile(data)
  const lines: Line[] = []
  for (let p = 1; p <= doc.numPages; p++) {
    const rows = await pageRows(await doc.getPage(p))
    let prevY: number | null = null
    for (const r of rows) {
      const text = r.text.replace(/\s+/g, ' ').trim()
      if (!text) continue
      lines.push({ text, size: Math.round(r.size * 10) / 10, y: r.y, page: p, gapBefore: prevY === null ? 999 : prevY - r.y })
      prevY = r.y
    }
    onPage?.(p, doc.numPages)
  }
  if (!lines.length) throw new Error(t('Das PDF enthält keinen Text (eingescannt?). Füge es stattdessen unter „Notizen fragen“ hinzu, dort liest es die Texterkennung.'))

  // body size = the font size with the most characters
  const bySize = new Map<number, number>()
  for (const l of lines) bySize.set(l.size, (bySize.get(l.size) ?? 0) + l.text.length)
  const body = [...bySize.entries()].sort((a, b) => b[1] - a[1])[0][0]

  // headers/footers: the same text (ignoring numbers) on many pages
  const pages = doc.numPages
  const seen = new Map<string, Set<number>>()
  const key = (t: string) => t.replace(/\d+/g, '#').toLowerCase()
  for (const l of lines) {
    const k = key(l.text)
    if (!seen.has(k)) seen.set(k, new Set())
    seen.get(k)!.add(l.page)
  }
  const repeated = (l: Line) => pages >= 3 && (seen.get(key(l.text))?.size ?? 0) >= Math.max(3, pages * 0.5)

  const out: string[] = []
  let para = ''
  const flush = () => {
    if (para) out.push(para, '')
    para = ''
  }
  let prevSize = body
  for (const l of lines) {
    if (repeated(l) || /^(\d+|page \d+( of \d+)?|seite \d+( von \d+)?|\d+ ?\/ ?\d+)$/i.test(l.text)) continue
    const ratio = l.size / body
    const short = l.text.length < 120
    if (ratio >= 1.15 && short) {
      flush()
      const level = ratio >= 1.6 ? 1 : ratio >= 1.3 ? 2 : 3
      // a heading split across two lines continues the previous heading
      const last = out.length >= 2 ? out[out.length - 2] : ''
      if (last.startsWith('#'.repeat(level) + ' ') && Math.abs(l.size - prevSize) < 0.2 && l.gapBefore < l.size * 1.6) {
        out[out.length - 2] = `${last} ${l.text}`
      } else out.push(`${'#'.repeat(level)} ${escapeMd(l.text)}`, '')
    } else if (BULLET.test(l.text)) {
      flush()
      para = `- ${escapeMd(l.text.replace(BULLET, ''))}`
    } else if (/^\d+[.)]\s+\S/.test(l.text) && l.text.length < 200) {
      flush()
      para = escapeMd(l.text)
    } else {
      const newPara = !para || l.gapBefore > l.size * 1.7 || Math.abs(l.size - prevSize) > 0.5
      if (newPara && !para.startsWith('- ')) flush()
      else if (newPara && para.startsWith('- ') && l.gapBefore > l.size * 1.7) flush()
      const text = escapeMd(l.text)
      if (!para) para = text
      else if (/[A-Za-zÄÖÜäöüß]-$/.test(para)) para = para.slice(0, -1) + text // undo hyphenation
      else para += ' ' + text
    }
    prevSize = l.size
  }
  flush()
  return { markdown: out.join('\n').replace(/\n{3,}/g, '\n\n').trim() + '\n', pages }
}

// PDF text is prose: keep characters that Markdown would read as syntax literal
// and separators that would turn prose into flashcards (" >> ", " :: ", "{{")
function escapeMd(s: string) {
  return s
    .replace(/([\\`*_[\]<>$])/g, '\\$1')
    .replace(/ \\>\\> /g, ' » ')
    .replace(/ :: /g, ' ∷ ')
    .replace(/\{\{/g, '{ {')
}
