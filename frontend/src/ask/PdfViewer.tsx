import { useEffect, useRef, useState } from 'react'
import type { PDFDocumentProxy } from 'pdfjs-dist'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { squash } from './api'

export interface PdfTarget {
  url: string
  title: string
  page: number
  /** marked on the page */
  text?: string
}

const OPEN = 'synapse:pdf'

/** Shows a PDF at a page, from anywhere in the app. */
export const openPdf = (target: PdfTarget) => window.dispatchEvent(new CustomEvent<PdfTarget>(OPEN, { detail: target }))

/** Once in the app: opens links to PDFs of the vault ("Skript, Seite 5") in the viewer. */
export function PdfLinks() {
  const [target, setTarget] = useState<PdfTarget | null>(null)
  useEffect(() => {
    const onOpen = (e: Event) => setTarget((e as CustomEvent<PdfTarget>).detail)
    const onClick = (e: MouseEvent) => {
      const a = e.target instanceof Element ? e.target.closest('a[href]') : null
      if (!(a instanceof HTMLAnchorElement) || e.button !== 0) return
      // the link's own parts: empty for an address that is not valid
      if (a.origin !== location.origin || !/^\/uploads\/[^/]+\.pdf$/i.test(a.pathname) || a.closest('.pdf-viewer')) return
      e.preventDefault()
      setTarget({ url: a.pathname, title: a.textContent || 'PDF', page: Number(/page=(\d+)/.exec(a.hash)?.[1]) || 1 })
    }
    window.addEventListener(OPEN, onOpen)
    document.addEventListener('click', onClick)
    return () => {
      window.removeEventListener(OPEN, onOpen)
      document.removeEventListener('click', onClick)
    }
  }, [])
  return target && <PdfViewer key={target.url} target={target} onClose={() => setTarget(null)} />
}

function PdfViewer({ target, onClose }: { target: PdfTarget; onClose: () => void }) {
  const [doc, setDoc] = useState<PDFDocumentProxy | null>(null)
  const [page, setPage] = useState(target.page)
  const [error, setError] = useState(false)
  const body = useRef<HTMLDivElement>(null)
  const canvas = useRef<HTMLCanvasElement>(null)
  const [marks, setMarks] = useState<{ left: number; top: number; width: number; height: number }[]>([])

  useEffect(() => setPage(target.page), [target])

  useEffect(() => {
    let gone = false
    let opened: PDFDocumentProxy | null = null
    void (async () => {
      try {
        const [{ openPdfFile }, res] = await Promise.all([import('../import/pdf'), fetch(target.url)])
        if (!res.ok) throw new Error(res.statusText)
        opened = await openPdfFile(await res.arrayBuffer())
        if (gone) void opened.loadingTask.destroy()
        else setDoc(opened)
      } catch {
        if (!gone) setError(true)
      }
    })()
    return () => {
      gone = true
      void opened?.loadingTask.destroy()
    }
  }, [target.url])

  const pages = doc?.numPages ?? 0
  const shown = Math.min(Math.max(1, page), Math.max(1, pages))
  useEffect(() => {
    if (!doc || !canvas.current || !body.current) return
    let task: { cancel: () => void; promise: Promise<void> } | null = null
    let gone = false
    void (async () => {
      try {
        const { pageRows } = await import('../import/pdf')
        const p = await doc.getPage(shown)
        if (gone || !canvas.current || !body.current) return
        const width = Math.min(body.current.clientWidth - 24, 900)
        const view = p.getViewport({ scale: width / p.getViewport({ scale: 1 }).width })
        const sharp = Math.min(window.devicePixelRatio || 1, 2)
        const c = canvas.current
        c.width = Math.floor(view.width * sharp)
        c.height = Math.floor(view.height * sharp)
        c.style.width = `${view.width}px`
        c.style.height = `${view.height}px`
        setMarks([])
        body.current.scrollTop = 0
        task = p.render({ canvas: c, viewport: view, transform: [sharp, 0, 0, sharp, 0, 0] })
        await task.promise
        if (gone || !target.text || shown !== target.page) return
        const rows = (await pageRows(p)).filter((r) => r.text.trim())
        const lines = rows.map((r) => squash(r.text))
        const wanted = squash(target.text)
        const all = lines.join('')
        const from = all.indexOf(wanted) >= 0 ? all.indexOf(wanted) : all.indexOf(wanted.slice(0, 40))
        if (gone || from < 0 || !wanted) return
        let at = 0
        const found = rows.filter((_, i) => {
          const start = at
          at += lines[i].length
          return at > from && start < from + wanted.length
        })
        const boxes = found.map((r) => {
          const [ax, ay] = view.convertToViewportPoint(r.x0, r.y - r.size * 0.25)
          const [bx, by] = view.convertToViewportPoint(r.x, r.y + r.size * 0.85)
          return { left: Math.min(ax, bx) - 2, top: Math.min(ay, by), width: Math.abs(bx - ax) + 4, height: Math.abs(by - ay) }
        })
        setMarks(boxes)
        if (boxes[0]) body.current?.scrollTo({ top: Math.max(0, boxes[0].top - 120) })
      } catch {
        if (!gone) setError(true)
      }
    })()
    return () => {
      gone = true
      task?.cancel()
    }
  }, [doc, shown, target])

  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key === 'Escape') onClose()
      else if (e.key === 'ArrowRight' || e.key === 'PageDown') setPage(Math.min(pages, shown + 1))
      else if (e.key === 'ArrowLeft' || e.key === 'PageUp') setPage(Math.max(1, shown - 1))
      else return
      e.preventDefault()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [onClose, pages, shown])

  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div className="modal pdf-viewer" role="dialog" aria-modal="true" aria-label={target.title}>
        <header>
          <b>{target.title}</b>
          {pages > 0 && (
            <span className="pdf-pages">
              <button className="icon-btn" aria-label={t('Vorige Seite')} disabled={shown <= 1} onClick={() => setPage(shown - 1)}><Icon name="back" /></button>
              {t('{n} von {total}', { n: shown, total: pages })}
              <button className="icon-btn" aria-label={t('Nächste Seite')} disabled={shown >= pages} onClick={() => setPage(shown + 1)}><Icon name="chevron" /></button>
            </span>
          )}
          <a className="btn ghost" href={`${target.url}#page=${shown}`} target="_blank" rel="noreferrer">{t('In neuem Tab')}</a>
          <button className="icon-btn" autoFocus aria-label={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
        </header>
        <div className="pdf-body" ref={body}>
          {error ? (
            <p className="error-text">{t('Das PDF lässt sich nicht öffnen.')}</p>
          ) : (
            <div className="pdf-page">
              <canvas ref={canvas} />
              {marks.map((m, i) => <span key={i} className="pdf-mark" style={m} />)}
              {!doc && <p className="muted">{t('Lädt…')}</p>}
            </div>
          )}
        </div>
      </div>
    </div>
  )
}
