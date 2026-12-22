import { isPhone } from '../useMedia'
/**
 * Reads the text of PDFs in the vault, page by page, so that questions can find it.
 * This happens in the browser because pdf.js is already here (import); the server
 * only stores and indexes the text.
 */
import { uploadImage } from '../editor/upload'
import { t } from '../i18n'
import { readScans } from '../ocr/runner'
import { askApi, type PdfSource } from './api'

const MAX_PAGES = 5000
const MAX_PAGE_TEXT = 50_000

async function readPages({ openPdfFile, pageRows }: typeof import('../import/pdf'), data: ArrayBuffer, onPage?: (page: number, total: number) => void): Promise<string[]> {
  const doc = await openPdfFile(data)
  try {
    const pages: string[] = []
    const total = Math.min(doc.numPages, MAX_PAGES)
    for (let p = 1; p <= total; p++) {
      const page = await doc.getPage(p)
      let text = ''
      let prev: { y: number; size: number } | null = null
      for (const row of await pageRows(page)) {
        const line = row.text.replace(/\s+/g, ' ').trim()
        if (!line) continue
        const paragraph = !prev || prev.y - row.y > row.size * 1.7 || Math.abs(prev.size - row.size) > 0.5 || /^[•◦▪–*-]\s/.test(line)
        if (paragraph) text += (text ? '\n' : '') + line
        else if (/\p{L}[-\u2010\u00ad]$/u.test(text) && /^\p{Ll}/u.test(line)) text = text.slice(0, -1) + line // undo hyphenation
        else text += ' ' + line
        prev = row
      }
      pages.push(text.slice(0, MAX_PAGE_TEXT))
      page.cleanup()
      onPage?.(p, total)
    }
    return pages
  } finally {
    void doc.loadingTask.destroy()
  }
}

const titles = new Map<string, string>() // of files added here; the server gives them random names
const MAX_FILE = 25 * 1024 * 1024 // what the server accepts

/** Puts a PDF into the vault as a source. Call readNewPdfs() afterwards. */
export async function addPdf(file: File): Promise<string> {
  if (!/\.pdf$/i.test(file.name)) throw new Error(t('„{name}“ ist kein PDF.', { name: file.name }))
  if (file.size > MAX_FILE - 10_000) throw new Error(t('„{name}“ ist zu groß (höchstens 25 MB).', { name: file.name }))
  const url = await uploadImage(new File([file], 'upload.pdf', { type: 'application/pdf' }))
  const name = decodeURIComponent(url.split('/').pop()!)
  titles.set(name, file.name.replace(/\.pdf$/i, ''))
  return name
}

let running: Promise<void> | null = null
let again = false

/** Reads every PDF whose text is not known yet, one after the other. */
export function readNewPdfs(onProgress?: (pdf: PdfSource, page: number, total: number) => void): Promise<void> {
  if (running) {
    again = true // a PDF may have been added meanwhile
    return running
  }
  const run = async () => {
    const failed = new Set<string>()
    do {
      again = false
      for (const pdf of (await askApi.sources()).pdfs) {
        if (pdf.status !== 'new' || failed.has(pdf.name)) continue
        try {
          const res = await fetch(pdf.url)
          if (!res.ok) throw new Error(res.statusText)
          const data = await res.arrayBuffer()
          const pdfjs = await import('../import/pdf') // only loads when needed
          // damaged or with a password: remembered as unreadable, so it is not tried again and again
          const pages = await readPages(pdfjs, data, (p, n) => onProgress?.(pdf, p, n)).catch(() => [])
          await askApi.setPdfText({ name: pdf.name, version: pdf.version, title: titles.get(pdf.name) ?? pdf.title, pages })
        } catch {
          failed.add(pdf.name) // not reachable, or replaced meanwhile: next time
        }
      }
    } while (again)
    if (!isPhone()) void readScans() // too much work for a phone
  }
  running = run().finally(() => (running = null))
  return running
}
