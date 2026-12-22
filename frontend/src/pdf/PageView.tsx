import type { PDFDocumentProxy, PDFPageProxy } from 'pdfjs-dist'
import { memo, useEffect, useLayoutEffect, useRef, useState } from 'react'
import type { OcrLine } from '../ocr/api'
import { t } from '../i18n'
import { samePlace, type Color, type Highlight, type Place } from './api'
import { pageText, type PageText } from './page'
import { steadySelection } from './selection'
import { boxesOf, findQuote, parseSelection, searchable, type Box, type Piece, type Range4 } from './text'

export interface PageHandle {
  page: number
  element: HTMLElement
  text: PageText
  pieces: Piece[]
}

/** A place to show: exactly, or by its words. */
export interface Target {
  page: number
  /** how far down, 0..1 */
  part?: number
  range?: Range4 | null
  text?: string
}

interface Props {
  pdf: string
  doc: PDFDocumentProxy
  number: number
  /** size on screen, from the first page until this one is known */
  width: number
  height: number
  near: boolean
  highlights: Highlight[]
  target: Target | null
  found: Range4[]
  foundNow: number
  /** counts up when the text of a scan has been recognised */
  version: number
  active: Place | null
  onSize: (page: number, width: number, height: number) => void
  onReady: (page: number, handle: PageHandle | null) => void
  onPick: (highlight: Highlight) => void
  /** below a scan without text */
  hint?: React.ReactNode
}

const MAX_PIXELS = 16_000_000 // phones refuse larger canvases

/** Puts recognised words exactly over their picture, invisible but selectable. */
function layScanText(layer: HTMLElement, lines: OcrLine[], width: number, height: number): Piece[] {
  const measure = document.createElement('canvas').getContext('2d')!
  const pieces: Piece[] = []
  lines.forEach((line, item) => {
    const [ax, ay, bx, by, , , dx, dy] = line.q.map((v, i) => v * (i % 2 ? height : width))
    const length = Math.hypot(bx - ax, by - ay)
    const size = Math.hypot(dx - ax, dy - ay)
    if (!(length > 0) || !(size > 0)) return
    const angle = Math.atan2(by - ay, bx - ax)
    measure.font = `${size}px sans-serif`
    line.w.forEach(([from, to, x0, x1], n) => {
      const next = line.w[n + 1]
      const text = line.t.slice(from, next ? next[0] : line.t.length)
      const span = document.createElement('span')
      span.textContent = text
      const wide = measure.measureText(line.t.slice(from, to)).width || 1
      span.style.left = `${ax + (bx - ax) * x0}px`
      span.style.top = `${ay + (by - ay) * x0}px`
      span.style.fontSize = `${size}px`
      span.style.transform = `rotate(${angle}rad) scaleX(${((x1 - x0) * length) / wide})`
      layer.append(span)
      if (span.firstChild) pieces.push({ node: span.firstChild as Text, item, offset: from })
    })
    layer.append(document.createElement('br'))
  })
  return pieces
}

type Mark = { boxes: Box[]; kind: 'highlight' | 'found' | 'now' | 'target'; color?: Color; highlight?: Highlight }

function PageView({ pdf, doc, number, width, height, near, highlights, target, found, foundNow, version, active, onSize, onReady, onPick, hint }: Props) {
  const box = useRef<HTMLDivElement>(null)
  const canvas = useRef<HTMLCanvasElement>(null)
  const layer = useRef<HTMLDivElement>(null)
  const [page, setPage] = useState<PDFPageProxy | null>(null)
  const [text, setText] = useState<PageText | null>(null)
  const [handle, setHandle] = useState<PageHandle | null>(null)
  const [marks, setMarks] = useState<Mark[]>([])
  const [failed, setFailed] = useState(false)

  useEffect(() => {
    if (!near || page) return
    let gone = false
    doc.getPage(number).then(
      (p) => {
        if (gone) return
        const v = p.getViewport({ scale: 1 })
        onSize(number, v.width, v.height)
        setPage(p)
      },
      () => !gone && setFailed(true),
    )
    return () => void (gone = true)
  }, [doc, number, near, page, onSize])

  useEffect(() => {
    if (!page || !near) return
    let gone = false
    pageText(pdf, page).then((x) => !gone && setText(x), () => !gone && setFailed(true))
    return () => void (gone = true)
  }, [pdf, page, near, version])

  // the picture
  useEffect(() => {
    const c = canvas.current
    if (!page || !near || !c) return
    const size = page.getViewport({ scale: 1 })
    const viewport = page.getViewport({ scale: width / size.width })
    const sharp = Math.min(window.devicePixelRatio || 1, 3, Math.sqrt(MAX_PIXELS / (viewport.width * viewport.height)))
    c.width = Math.floor(viewport.width * sharp)
    c.height = Math.floor(viewport.height * sharp)
    const task = page.render({ canvas: c, viewport, transform: [sharp, 0, 0, sharp, 0, 0] })
    task.promise.catch((e) => (e as Error).name !== 'RenderingCancelledException' && setFailed(true))
    return () => {
      task.cancel()
      c.width = c.height = 0 // far away: give the memory back
    }
  }, [page, near, width])

  // the text over it
  useEffect(() => {
    const el = layer.current
    if (!page || !near || !text || !el || !box.current) return
    let gone = false
    let release = () => {}
    let cancel = () => {}
    const element = box.current
    const ready = (pieces: Piece[]) => {
      release = steadySelection(el)
      const h = { page: number, element, text, pieces }
      setHandle(h)
      onReady(number, h)
    }
    el.replaceChildren()
    if (text.kind === 'scan') {
      el.removeAttribute('data-main-rotation')
      ready(layScanText(el, text.lines, width, height))
    } else
      void (async () => {
        const { TextLayer } = await import('pdfjs-dist')
        const viewport = page.getViewport({ scale: width / page.getViewport({ scale: 1 }).width })
        if (gone) return
        el.style.setProperty('--total-scale-factor', String(viewport.scale))
        const layerTask = new TextLayer({ textContentSource: { items: text.raw, styles: (await page.getTextContent()).styles, lang: null }, container: el, viewport })
        cancel = () => layerTask.cancel()
        await layerTask.render()
        if (!gone) ready(layerTask.textDivs.flatMap((d, item) => (d.firstChild instanceof Text ? [{ node: d.firstChild, item, offset: 0 }] : [])))
      })().catch(() => {})
    return () => {
      gone = true
      cancel()
      release()
      el.replaceChildren()
      setHandle(null)
      onReady(number, null)
    }
  }, [page, near, text, width, height, number, onReady])

  // where the marks are
  useLayoutEffect(() => {
    if (!handle) return setMarks([])
    const rect = handle.element.getBoundingClientRect()
    const boxes = (range: Range4) => boxesOf(handle.pieces, range, rect)
    const out: Mark[] = highlights.flatMap((h) => {
      const range = parseSelection(h.selection)
      return range ? [{ boxes: boxes(range), kind: 'highlight' as const, color: h.color, highlight: h }] : []
    })
    found.forEach((range, i) => out.push({ boxes: boxes(range), kind: i === foundNow ? 'now' : 'found' }))
    if (target?.page === number) {
      const range = target.range ?? (target.text ? findQuote(searchable(handle.text.items), target.text) : null)
      if (range && !highlights.some((h) => h.selection === range.join(','))) out.push({ boxes: boxes(range), kind: 'target' })
    }
    setMarks(out)
  }, [handle, highlights, found, foundNow, target, number])

  const percent = (v: number) => `${v * 100}%`
  const scan = text?.kind === 'scan' ? text.state : null
  return (
    <div className="pdf-page" ref={box} data-page={number} style={{ width, height }} aria-label={t('Seite {n}', { n: number })}>
      <canvas ref={canvas} />
      {marks.map((m, i) =>
        m.boxes.map((b, k) => (
          <span
            key={`${i}:${k}`}
            className={`pdf-mark ${m.kind} ${m.color ?? ''} ${m.highlight && active && samePlace(m.highlight, active) ? 'active' : ''}`}
            data-selection={m.highlight?.selection}
            style={{ left: percent(b.left), top: percent(b.top), width: percent(b.width), height: percent(b.height) }}
          />
        )),
      )}
      <div
        className="pdf-text" ref={layer}
        onClick={(e) => {
          // a highlight lies below the text so that its words can still be selected
          if (!window.getSelection()?.isCollapsed || !box.current) return
          const r = box.current.getBoundingClientRect()
          const [x, y] = [(e.clientX - r.left) / r.width, (e.clientY - r.top) / r.height]
          const hit = marks.find((m) => m.highlight && m.boxes.some((b) => x >= b.left && x <= b.left + b.width && y >= b.top && y <= b.top + b.height))
          if (hit?.highlight) onPick(hit.highlight)
        }}
      />
      {failed && <p className="pdf-hint error-text">{t('Diese Seite lässt sich nicht anzeigen.')}</p>}
      {(scan === 'none' || scan === 'empty') && (
        <div className="pdf-hint">{scan === 'empty' ? t('Hier wurde kein lesbarer Text gefunden. Handschrift wird nicht erkannt.') : hint}</div>
      )}
    </div>
  )
}

export default memo(PageView)
