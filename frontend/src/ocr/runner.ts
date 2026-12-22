/**
 * Reads scanned PDF pages and pictures in the background, one page after the other. The browser draws
 * the page, the server recognises the text and keeps it, so it can stop and go on at any time.
 */
import type { PDFDocumentProxy, PDFPageProxy } from 'pdfjs-dist'
import { useSyncExternalStore } from 'react'
import { ocrApi, type OcrPage, type Picture } from './api'

const LONG_SIDE = 2200 // about 190 dpi for A4, more does not read better
const PAUSE = 400 // ms between two pages

export interface OcrProgress {
  running: boolean
  name: string
  kind: 'pdf' | 'image'
  page: number
  done: number
  total: number
  /** the last page that got its text */
  finished: { name: string; page: number } | null
  error: string
}

let progress: OcrProgress = { running: false, name: '', kind: 'pdf', page: 0, done: 0, total: 0, finished: null, error: '' }
const listeners = new Set<() => void>()
function set(change: Partial<OcrProgress>) {
  progress = { ...progress, ...change }
  listeners.forEach((l) => l())
}
const subscribe = (l: () => void) => {
  listeners.add(l)
  return () => void listeners.delete(l)
}
export const useOcrProgress = () => useSyncExternalStore(subscribe, () => progress)

const wait = (ms: number) => new Promise((r) => setTimeout(r, ms))

function toGray(canvas: HTMLCanvasElement): Picture {
  const { width, height } = canvas
  const { data } = canvas.getContext('2d', { willReadFrequently: true })!.getImageData(0, 0, width, height)
  const gray = new Uint8Array(width * height)
  for (let i = 0, k = 0; i < gray.length; i++, k += 4) gray[i] = (data[k] * 299 + data[k + 1] * 587 + data[k + 2] * 114) / 1000
  return { gray, width, height }
}

async function drawPage(page: PDFPageProxy): Promise<Picture> {
  const size = page.getViewport({ scale: 1 })
  const viewport = page.getViewport({ scale: LONG_SIDE / Math.max(size.width, size.height) })
  const canvas = document.createElement('canvas')
  canvas.width = Math.max(1, Math.floor(viewport.width))
  canvas.height = Math.max(1, Math.floor(viewport.height))
  try {
    await page.render({ canvas, viewport, background: '#fff' }).promise
    return toGray(canvas)
  } finally {
    canvas.width = canvas.height = 0 // Safari keeps the memory otherwise
  }
}

/** null for icons and lines, where nothing can be read. */
async function drawImage(url: string): Promise<Picture | null> {
  const img = new Image()
  img.src = url
  await img.decode()
  const long = Math.max(img.naturalWidth, img.naturalHeight)
  if (Math.min(img.naturalWidth, img.naturalHeight) < 24 || long < 60) return null
  const scale = long > LONG_SIDE ? LONG_SIDE / long : long < LONG_SIDE / 2 ? 2 : 1 // small letters read better enlarged
  const canvas = document.createElement('canvas')
  canvas.width = Math.max(1, Math.round(img.naturalWidth * scale))
  canvas.height = Math.max(1, Math.round(img.naturalHeight * scale))
  const ctx = canvas.getContext('2d', { willReadFrequently: true })!
  ctx.fillStyle = '#fff'
  ctx.fillRect(0, 0, canvas.width, canvas.height)
  ctx.drawImage(img, 0, 0, canvas.width, canvas.height)
  return toGray(canvas)
}

const statusOf = (e: unknown) => (e as { status?: number }).status

/** Sends one page; waits its turn if the server is busy with another one. */
async function send(name: string, page: number, picture: Picture | null, signal?: AbortSignal): Promise<OcrPage> {
  for (;;) {
    try {
      return await ocrApi.read(name, page, picture, signal)
    } catch (e) {
      if (statusOf(e) !== 429) throw e
      await wait(1500)
      signal?.throwIfAborted()
    }
  }
}

/** Reads a single page now, because the user asked for it in the viewer. */
export async function readPageNow(pdf: string, page: PDFPageProxy, signal?: AbortSignal): Promise<OcrPage> {
  const result = await send(pdf, page.pageNumber, await drawPage(page), signal)
  set({ finished: { name: pdf, page: page.pageNumber } })
  return result
}

let abort: AbortController | null = null
let again = false

const failed = new Set<string>() // not tried again before the next start

async function work(signal: AbortSignal) {
  do {
    again = false
    const files = (await ocrApi.pending()).filter((f) => !failed.has(f.name))
    if (!files.length) return
    set({ running: true, error: '', done: 0, total: files.reduce((n, f) => n + f.pages.length, 0) })
    for (const file of files) {
      let doc: PDFDocumentProxy | null = null
      try {
        for (const page of file.pages) {
          signal.throwIfAborted()
          set({ name: file.name, kind: file.kind, page })
          if (file.kind === 'image') await send(file.name, 0, await drawImage(file.url), signal)
          else {
            if (!doc) {
              const [{ openPdfFile }, res] = await Promise.all([import('../import/pdf'), fetch(file.url, { signal })])
              if (!res.ok) throw new Error(res.statusText)
              doc = await openPdfFile(await res.arrayBuffer())
            }
            const p: PDFPageProxy = await doc.getPage(page)
            await send(file.name, page, await drawPage(p), signal)
            p.cleanup()
          }
          set({ done: progress.done + 1, finished: { name: file.name, page } })
          await wait(PAUSE)
        }
      } catch (e) {
        signal.throwIfAborted()
        if (statusOf(e) === 409) throw e // removed or stopped
        failed.add(file.name) // damaged, or gone meanwhile: the others go on
      } finally {
        void doc?.loadingTask.destroy()
      }
    }
  } while (again)
}

/** Reads everything that is still open. Does nothing if it is not installed, switched off or running already. */
export async function readScans(): Promise<void> {
  if (abort) {
    again = true
    return
  }
  const controller = new AbortController()
  abort = controller
  try {
    const status = await ocrApi.status()
    if (!status.installed || !status.auto) return
    // two windows would only get in each other's way
    if (navigator.locks) await navigator.locks.request('synapse-ocr', { ifAvailable: true }, async (lock) => void (lock && (await work(controller.signal))))
    else await work(controller.signal)
  } catch (e) {
    if (!controller.signal.aborted) set({ error: (e as Error).message })
  } finally {
    abort = null
    set({ running: false })
  }
}

/** Stops at once and stays stopped until the user goes on. */
export async function pauseScans() {
  abort?.abort()
  await ocrApi.setAuto(false).catch(() => {})
}

export async function resumeScans() {
  await ocrApi.setAuto(true)
  void readScans()
}
