import type { PDFDocumentProxy } from 'pdfjs-dist'
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react'
import type { NoteSummary } from '../api'
import type { PdfTarget } from '../ask/PdfViewer'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { ocrApi, type OcrStatus } from '../ocr/api'
import { readPageNow, useOcrProgress } from '../ocr/runner'
import { useMedia, usePhone } from '../useMedia'
import { useBack } from '../back'
import MoreMenu from '../components/MoreMenu'
import { COLORS, colorName, pdfApi, samePlace, toColor, type Color, type Highlight, type Highlights, type Place } from './api'
import CardDialog from './CardDialog'
import { findExisting, type Found } from './existing'
import HighlightSheet from './HighlightSheet'
import NotePicker from './NotePicker'
import { pageText } from './page'
import PageView, { type PageHandle, type Target } from './PageView'
import { dismissed, dismiss, placeIn, rememberPlace } from './places'
import SidePanel, { outlineOf, type OutlineEntry } from './SidePanel'
import { boxesOf, findAll, findQuote, parseSelection, searchable, selectedRange, textBetween, type Range4, type Searchable } from './text'
import { useDialog } from '../components/useDialog'

interface Props {
  target: PdfTarget
  notes: NoteSummary[]
  onOpenNote: (id: number) => void
  onSettings: () => void
  /** a note was written */
  onChanged: () => void
  onClose: () => void
}

const GAP = 12
const MIN_ZOOM = 0.5
const MAX_ZOOM = 4
const NO_RANGES: Range4[] = []
const NO_HIGHLIGHTS: Highlight[] = []

/** Something marked with the pointer or an existing highlight, on one page. */
export type Quote = Place & { text: string; color: Color }

type Dialog = { kind: 'card' | 'note'; quote: Quote } | null
type Hit = { page: number; range: Range4 }

export default function Viewer({ target, notes, onOpenNote, onSettings, onChanged, onClose }: Props) {
  const pdf = useMemo(() => decodeURIComponent(target.url.split('#')[0].split('/').pop()!), [target.url])
  const phone = usePhone()
  // A tablet on its side has room for the note at the left, to read and write at the same time.
  const beside = useMedia('(pointer: coarse) and (min-width: 1000px)') && !phone
  const narrow = phone || beside
  const [doc, setDoc] = useState<PDFDocumentProxy | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [message, setMessage] = useState<{ text: string; action?: string; run?: () => void } | null>(null)

  useEffect(() => {
    if (!message) return
    const timer = setTimeout(() => setMessage(null), message.action ? 12_000 : 6000)
    return () => clearTimeout(timer)
  }, [message])

  // ---- opening ----
  useEffect(() => {
    let gone = false
    let opened: PDFDocumentProxy | null = null
    void (async () => {
      try {
        const [{ openPdfFile }, res] = await Promise.all([import('../import/pdf'), fetch(target.url)])
        if (!res.ok) throw new Error(res.statusText)
        opened = await openPdfFile(await res.arrayBuffer())
        const first = (await opened.getPage(1)).getViewport({ scale: 1 })
        if (gone) return void opened.loadingTask.destroy()
        setSizes({ 1: first.height / first.width })
        setDoc(opened)
      } catch {
        if (!gone) setError(t('Das PDF lässt sich nicht öffnen.'))
      }
    })()
    return () => {
      gone = true
      void opened?.loadingTask.destroy()
    }
  }, [target.url])
  const pages = doc?.numPages ?? 0

  // ---- layout: only the pages around the visible part exist ----
  const body = useRef<HTMLDivElement>(null)
  const [room, setRoom] = useState({ width: 0, height: 0 })
  const [zoom, setZoom] = useState(() => placeIn(pdf)?.zoom ?? 1)
  const [sizes, setSizes] = useState<Record<number, number>>({}) // height / width
  const [scroll, setScroll] = useState(0)
  const place = useRef({ page: target.page ?? placeIn(pdf)?.page ?? 1, part: target.page ? 0 : (placeIn(pdf)?.part ?? 0) })

  useLayoutEffect(() => {
    const el = body.current
    if (!el) return
    const measure = () => setRoom({ width: el.clientWidth, height: el.clientHeight })
    measure()
    const observer = new ResizeObserver(measure)
    observer.observe(el)
    return () => observer.disconnect()
  }, [])

  const width = Math.max(100, Math.round(Math.min(room.width - 2 * GAP, 900) * zoom))
  const { tops, heights, total } = useMemo(() => {
    const tops = [0]
    const heights = [0]
    let y = GAP
    for (let p = 1; p <= pages; p++) {
      tops.push(y)
      heights.push(Math.round(width * Math.min(20, sizes[p] ?? sizes[1] ?? 1.414)))
      y += heights[p] + GAP
    }
    return { tops, heights, total: y }
  }, [pages, width, sizes])

  const pageAt = useCallback(
    (y: number) => {
      let low = 1
      let high = Math.max(1, pages)
      while (low < high) {
        const middle = Math.ceil((low + high) / 2)
        if (tops[middle] <= y) low = middle
        else high = middle - 1
      }
      return low
    },
    [pages, tops],
  )

  // zooming, turning the phone, or learning the real size of a page: stay at the same place
  useLayoutEffect(() => {
    if (!pages || !body.current || !room.width) return
    const p = Math.min(Math.max(1, place.current.page), pages)
    body.current.scrollTop = tops[p] - GAP + place.current.part * heights[p]
    setScroll(body.current.scrollTop)
  }, [pages, tops, heights, room.width])

  const onScroll = () => {
    const el = body.current
    if (!el || !pages) return
    setScroll(el.scrollTop)
    const p = pageAt(el.scrollTop + GAP)
    place.current = { page: p, part: (el.scrollTop + GAP - tops[p]) / heights[p] }
  }
  const first = pages ? Math.max(1, pageAt(scroll) - 1) : 1
  const last = pages ? Math.min(pages, pageAt(scroll + room.height) + 1) : 0
  const current = pages ? pageAt(scroll + room.height / 3) : 1

  useEffect(() => {
    if (!pages) return
    const timer = setTimeout(() => rememberPlace(pdf, { ...place.current, zoom }), 500)
    return () => clearTimeout(timer)
  }, [pdf, pages, scroll, zoom])

  const changeZoom = useCallback((by: number) => setZoom((z) => Math.min(MAX_ZOOM, Math.max(MIN_ZOOM, Math.round(z * by * 20) / 20))), [])
  useEffect(() => {
    const el = body.current
    if (!el) return
    const wheel = (e: WheelEvent) => {
      if (!e.ctrlKey && !e.metaKey) return
      e.preventDefault() // the page would zoom, not the PDF
      changeZoom(e.deltaY < 0 ? 1.1 : 1 / 1.1)
    }
    el.addEventListener('wheel', wheel, { passive: false })
    return () => el.removeEventListener('wheel', wheel)
  }, [changeZoom])

  // ---- going to a place ----
  const [goal, setGoal] = useState<Target | null>(null)
  const arrive = useRef<Target | null>(null)
  const handles = useRef(new Map<number, PageHandle>())

  const showIn = useCallback((h: PageHandle, to: Target) => {
    const el = body.current
    const range = to.range ?? (to.text ? findQuote(searchable(h.text.items), to.text) : null)
    const box = range && boxesOf(h.pieces, range, h.element.getBoundingClientRect())[0]
    if (!el || !box) return
    const slot = h.element.parentElement!
    const y = slot.offsetTop + box.top * h.element.offsetHeight
    if (y < el.scrollTop + 40 || y > el.scrollTop + el.clientHeight * 0.7) el.scrollTop = Math.max(0, y - el.clientHeight / 3)
    const x = slot.offsetLeft + box.left * h.element.offsetWidth
    if (x < el.scrollLeft || x > el.scrollLeft + el.clientWidth - 60) el.scrollLeft = Math.max(0, x - 40)
  }, [])

  const goTo = useCallback(
    (to: Target) => {
      const el = body.current
      const p = Math.min(Math.max(1, to.page), pages)
      if (!el || !pages) return
      const exact = !!(to.range || to.text)
      const h = handles.current.get(p)
      arrive.current = exact && !h ? { ...to, page: p } : null
      if (exact && h) return showIn(h, to)
      place.current = { page: p, part: to.part ?? 0 }
      el.scrollTop = tops[p] - GAP + place.current.part * heights[p]
      if (!exact) el.focus({ preventScroll: true })
    },
    [pages, tops, heights, showIn],
  )

  // the place the link points to
  const opened = useRef<PdfTarget | null>(null)
  useEffect(() => {
    if (!pages || !room.width || opened.current === target) return
    opened.current = target
    if (!target.page) return
    const to = { page: target.page, range: parseSelection(target.selection), text: target.text }
    setGoal(to)
    goTo(to)
  }, [pages, room.width, target, goTo])

  const onReady = useCallback(
    (p: number, h: PageHandle | null) => {
      if (h) handles.current.set(p, h)
      else handles.current.delete(p)
      if (h && arrive.current?.page === p) {
        const to = arrive.current
        arrive.current = null
        showIn(h, to)
      }
    },
    [showIn],
  )
  const onSize = useCallback((p: number, w: number, h: number) => setSizes((s) => (Math.abs((s[p] ?? 0) - h / w) < 0.001 ? s : { ...s, [p]: h / w })), [])

  // ---- highlights ----
  const [highlights, setHighlights] = useState<Highlights>({ note_id: 0, items: [] })
  const [active, setActive] = useState<Highlight | null>(null)
  const [dialog, setDialog] = useState<Dialog>(null)
  const [color, setColor] = useState<Color>('yellow')
  const byPage = useMemo(() => {
    const map = new Map<number, Highlight[]>()
    for (const h of highlights.items) map.set(h.page, [...(map.get(h.page) ?? []), h])
    return map
  }, [highlights])
  const reload = useCallback(() => pdfApi.list(pdf).then(setHighlights), [pdf])
  useEffect(() => void reload().catch(() => {}), [reload])

  /** Runs a change; what went wrong is shown, nothing is lost silently. */
  const change = async (run: () => Promise<Highlights>): Promise<Highlights | null> => {
    try {
      const now = await run()
      setHighlights(now)
      onChanged()
      return now
    } catch (e) {
      setMessage({ text: t('Nicht gespeichert: {message}', { message: (e as Error).message }) })
      return null
    }
  }

  // ---- what is selected ----
  const [picked, setPicked] = useState<{ quotes: Quote[]; x: number; y: number } | null>(null)
  useEffect(() => {
    let down = false
    let timer = 0
    const look = () => {
      const selection = window.getSelection()
      const range = selection?.rangeCount && !selection.isCollapsed ? selection.getRangeAt(0) : null
      const quotes: Quote[] = []
      let at = { x: 0, y: 0 }
      if (range && body.current?.contains(range.commonAncestorContainer))
        for (const [page, h] of [...handles.current].sort((a, b) => a[0] - b[0])) {
          const part = selectedRange(h.pieces, range)
          const text = part && textBetween(h.text.items, part)
          if (!part || !text) continue
          if (!quotes.length) {
            const rect = h.element.getBoundingClientRect()
            const box = boxesOf(h.pieces, part, rect)[0]
            if (box) at = { x: rect.left + (box.left + box.width / 2) * rect.width, y: rect.top + box.top * rect.height }
          }
          quotes.push({ page, selection: part.join(','), text: text.slice(0, 15_000), color: 'yellow' })
        }
      setPicked(quotes.length ? { quotes, ...at } : null)
    }
    const later = () => {
      clearTimeout(timer)
      timer = window.setTimeout(() => !down && look(), 120)
    }
    const press = (e: PointerEvent) => void (down = e.pointerType === 'mouse')
    const release = () => {
      down = false
      later()
    }
    // The note beside it takes the selection back while it has the focus.
    const selected = () => {
      const now = document.activeElement
      const node = window.getSelection()?.anchorNode
      if (node && body.current?.contains(node) && now instanceof HTMLElement && now.closest('.main')) now.blur()
      later()
    }
    document.addEventListener('selectionchange', selected)
    document.addEventListener('pointerdown', press)
    document.addEventListener('pointerup', release)
    return () => {
      clearTimeout(timer)
      document.removeEventListener('selectionchange', selected)
      document.removeEventListener('pointerdown', press)
      document.removeEventListener('pointerup', release)
    }
  }, [])
  const unselect = () => {
    window.getSelection()?.removeAllRanges()
    setPicked(null)
  }

  const mark = async (c: Color, comment: boolean) => {
    if (!picked) return
    setColor(c)
    const quotes = picked.quotes.map((q) => ({ ...q, color: c }))
    const now = await change(() => pdfApi.add(pdf, quotes))
    if (!now) return
    unselect()
    const made = now.items.find((h) => samePlace(h, quotes[0]))
    if (comment && made) setActive(made)
  }

  const removeHighlight = async (h: Highlight) => {
    if (!(await change(() => pdfApi.remove(pdf, h)))) return
    setActive(null)
    setMessage({
      text: h.cards ? t('Markierung entfernt. Die Karten dazu bleiben in der Notiz.') : t('Markierung entfernt.'),
      action: t('Rückgängig'),
      run: () => void change(() => pdfApi.add(pdf, [h])).then(() => setMessage(null)),
    })
  }

  // ---- highlights of other programs in this file ----
  const [foreign, setForeign] = useState<Found[]>([])
  useEffect(() => {
    if (!doc || dismissed(pdf)) return
    let gone = false
    findExisting(doc, () => gone).then((all) => !gone && setForeign(all), () => {})
    return () => void (gone = true)
  }, [doc, pdf])
  const offered = useMemo(() => foreign.filter((f) => !highlights.items.some((h) => samePlace(h, f))), [foreign, highlights])
  const takeOver = async () => {
    // in portions, a request must not get too large
    for (let i = 0; i < offered.length; i += 200) if (!(await change(() => pdfApi.add(pdf, offered.slice(i, i + 200))))) return
    setMessage({ text: t('{n} Markierungen übernommen.', { n: offered.length }) })
  }

  // ---- scans ----
  const [ocr, setOcr] = useState<OcrStatus | null>(null)
  const [reading, setReading] = useState(0) // page read because of the button
  const [readError, setReadError] = useState<string | null>(null)
  const [versions, setVersions] = useState<Record<number, number>>({})
  const progress = useOcrProgress()
  useEffect(() => void ocrApi.status().then(setOcr, () => {}), [])
  useEffect(() => {
    const f = progress.finished
    if (f?.name !== pdf) return
    setVersions((v) => ({ ...v, [f.page]: (v[f.page] ?? 0) + 1 }))
    texts.current.delete(f.page)
  }, [progress.finished, pdf])
  const readPage = async (p: number) => {
    if (!doc) return
    setReading(p)
    setReadError(null)
    try {
      await readPageNow(pdf, await doc.getPage(p))
    } catch (e) {
      setReadError((e as Error).message)
    } finally {
      setReading(0)
    }
  }
  const scanHint = (p: number) => {
    if (reading === p || (progress.running && progress.name === pdf && progress.page === p)) return t('Text wird erkannt…')
    if (readError) return <span className="error-text">{t('Der Text konnte nicht erkannt werden: {message}', { message: readError })}</span>
    if (ocr?.installed)
      return <>{t('Eingescannte Seite.')} <button className="link-btn" disabled={reading > 0} onClick={() => void readPage(p)}>{t('Text erkennen')}</button></>
    if (ocr?.manage)
      return <>{t('Eingescannte Seite. Mit der Texterkennung kannst du sie durchsuchen und markieren.')} <button className="link-btn" onClick={() => (onClose(), onSettings())}>{t('Einrichten')}</button></>
    return t('Eingescannte Seite ohne Text.')
  }

  // ---- search ----
  const [searching, setSearching] = useState(false)
  const [query, setQuery] = useState('')
  const [hits, setHits] = useState<Hit[]>([])
  const [hit, setHit] = useState(-1)
  const [searchDone, setSearchDone] = useState(true)
  const texts = useRef(new Map<number, Searchable>())
  const currentRef = useRef(current)
  currentRef.current = current
  const goToRef = useRef(goTo)
  goToRef.current = goTo
  useEffect(() => {
    setHits([])
    setHit(-1)
    if (!doc || !searching || !query.trim()) return setSearchDone(true)
    let gone = false
    setSearchDone(false)
    const timer = setTimeout(async () => {
      const found: Hit[] = []
      const from = currentRef.current
      let shown = false
      for (let p = 1; p <= doc.numPages && found.length < 2000; p++) {
        let text = texts.current.get(p)
        if (!text) {
          text = searchable((await pageText(pdf, await doc.getPage(p))).items)
          texts.current.set(p, text)
        }
        if (gone) return
        for (const range of findAll(text, query)) found.push({ page: p, range })
        const at = found.findIndex((h) => h.page >= from)
        if ((!shown && at >= 0) || p % 25 === 0 || p === doc.numPages) setHits([...found])
        if (!shown && (at >= 0 || (p === doc.numPages && found.length))) {
          shown = true
          setHit(Math.max(0, at))
          goToRef.current(found[Math.max(0, at)])
        }
      }
      setSearchDone(true)
    }, 250)
    return () => {
      gone = true
      clearTimeout(timer)
    }
  }, [doc, pdf, query, searching])
  const step = (by: number) => {
    if (!hits.length) return
    const n = (hit + by + hits.length) % hits.length
    setHit(n)
    goTo(hits[n])
  }
  const hitsByPage = useMemo(() => {
    const map = new Map<number, Range4[]>()
    for (const h of hits) map.set(h.page, [...(map.get(h.page) ?? []), h.range])
    return map
  }, [hits])

  // ---- contents and list of highlights ----
  const [panel, setPanel] = useState(false)
  const [outline, setOutline] = useState<OutlineEntry[]>([])
  useEffect(() => {
    if (!doc) return
    let gone = false
    outlineOf(doc).then((o) => !gone && setOutline(o), () => {})
    return () => void (gone = true)
  }, [doc])
  useBack(onClose)
  useBack(() => setSearching(false), searching)
  useBack(() => setPanel(false), panel)
  const fromPanel = (to: Target) => {
    if (narrow) setPanel(false)
    goTo(to)
  }

  const dialogBox = useDialog()
  const toNote = (id: number) => {
    if (!beside) onClose()
    onOpenNote(id)
  }

  // ---- keyboard ----
  const keys = useRef<(e: KeyboardEvent) => void>(() => {})
  keys.current = (e) => {
    if (dialog) return // has its own
    if (beside && e.target instanceof Element && e.target.closest('.main, .modal:not(.pdf-viewer)')) return // written in the note
    const typing = e.target instanceof Element && !!e.target.closest('input, textarea, select')
    if (e.key === 'Escape') {
      if (active) setActive(null)
      else if (picked) unselect()
      else if (searching) setSearching(false)
      else if (panel && narrow) setPanel(false)
      else onClose()
    } else if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'f') setSearching(true)
    else if ((e.ctrlKey || e.metaKey) && (e.key === '+' || e.key === '=')) changeZoom(1.2)
    else if ((e.ctrlKey || e.metaKey) && e.key === '-') changeZoom(1 / 1.2)
    else if ((e.ctrlKey || e.metaKey) && e.key === '0') setZoom(1)
    else if (typing || e.ctrlKey || e.metaKey || e.altKey || e.shiftKey) return
    else if (e.key === 'ArrowRight') goTo({ page: current + 1 })
    else if (e.key === 'ArrowLeft') goTo({ page: current - 1 })
    else return
    e.preventDefault()
    e.stopPropagation()
  }
  useEffect(() => {
    const key = (e: KeyboardEvent) => keys.current(e)
    window.addEventListener('keydown', key, true)
    return () => window.removeEventListener('keydown', key, true)
  }, [])
  useEffect(() => void (pages && body.current?.focus({ preventScroll: true })), [pages])

  // a link is often called "Seite 5", but a file name says even less
  const bare = (name: string) => name.replace(/\.pdf$/i, '')
  const title = bare(highlights.title && bare(highlights.title) !== bare(pdf) ? highlights.title : target.title)
  const toolbar = picked && !dialog && (
    <div
      className="pdf-tools" role="toolbar" aria-label={t('Ausgewählter Text')}
      style={phone ? undefined : { left: Math.min(Math.max(picked.x, 230 + (beside ? window.innerWidth / 2 : 0)), window.innerWidth - 230), top: Math.min(Math.max(picked.y - 52, 76), window.innerHeight - 80) }}
      onPointerDown={(e) => e.preventDefault()} // keeps the selection
      onMouseDown={(e) => e.preventDefault()}
    >
      {COLORS.map((c) => <button key={c} className={`pdf-color ${c}`} aria-label={t('{color} markieren', { color: colorName(c) })} title={t('{color} markieren', { color: colorName(c) })} onClick={() => void mark(c, false)} />)}
      <button className="pdf-tool" onClick={() => void mark(color, true)}><Icon name="chat" /> {t('Kommentar')}</button>
      <button className="pdf-tool" onClick={() => setDialog({ kind: 'card', quote: { ...picked.quotes[0], color } })}><Icon name="cards" /> {t('Karte')}</button>
      <button className="pdf-tool" onClick={() => setDialog({ kind: 'note', quote: { ...picked.quotes[0], color } })}><Icon name="note" /> {t('In Notiz')}</button>
    </div>
  )

  return (
    <>
      <div className={`modal-backdrop ${beside ? 'beside' : ''}`} onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
        <div className="modal pdf-viewer" ref={dialogBox} role="dialog" aria-modal={!beside} aria-label={title}>
          <header>
            {narrow && <button className="icon-btn" aria-label={t('Zurück')} title={t('Zurück')} onClick={() => (panel ? setPanel(false) : onClose())}><Icon name="back" /></button>}
            {!narrow && <button className={`icon-btn ${panel ? 'on' : ''}`} aria-label={t('Inhalt und Markierungen')} title={t('Inhalt und Markierungen')} aria-expanded={panel} onClick={() => setPanel(!panel)}><Icon name="sidebar" /></button>}
            <b title={title}>{title}</b>
            {pages > 0 && (
              <span className="pdf-pages">
                {!narrow && <button className="icon-btn" aria-label={t('Vorige Seite')} disabled={current <= 1} onClick={() => goTo({ page: current - 1 })}><Icon name="back" /></button>}
                <PageInput page={current} total={pages} onGo={(page) => goTo({ page })} />
                {!narrow && <button className="icon-btn" aria-label={t('Nächste Seite')} disabled={current >= pages} onClick={() => goTo({ page: current + 1 })}><Icon name="chevron" /></button>}
              </span>
            )}
            {!narrow && <span className="pdf-zoom">
              <button className="icon-btn" aria-label={t('Kleiner')} title={t('Kleiner')} disabled={zoom <= MIN_ZOOM} onClick={() => changeZoom(1 / 1.2)}><span className="pdf-minus">−</span></button>
              <button className="pdf-percent" title={t('An die Breite anpassen')} onClick={() => setZoom(1)}>{Math.round(zoom * 100)} %</button>
              <button className="icon-btn" aria-label={t('Größer')} title={t('Größer')} disabled={zoom >= MAX_ZOOM} onClick={() => changeZoom(1.2)}><Icon name="plus" /></button>
            </span>}
            <button className={`icon-btn ${searching ? 'on' : ''}`} aria-label={t('Im PDF suchen')} title={t('Im PDF suchen')} onClick={() => setSearching(!searching)}><Icon name="search" /></button>
            {narrow && (
              <MoreMenu items={[
                { icon: 'sidebar', label: t('Inhalt und Markierungen'), run: () => setPanel(true) },
                { icon: 'plus', label: t('Größer'), run: () => changeZoom(1.5) },
                zoom > 1 && { icon: 'fit', label: t('An die Breite anpassen'), run: () => setZoom(1) },
                { icon: 'link', label: t('In neuem Tab'), run: () => void window.open(`${target.url}#page=${current}`, '_blank', 'noreferrer') },
              ]} />
            )}
            {!narrow && <a className="btn ghost" href={`${target.url}#page=${current}`} target="_blank" rel="noreferrer">{t('In neuem Tab')}</a>}
            {!narrow && <button className="icon-btn" aria-label={t('Schließen')} onClick={onClose}><Icon name="x" /></button>}
          </header>
          {searching && (
            <div className="pdf-search">
              <input
                className="text-input" autoFocus value={query} placeholder={t('Im PDF suchen')} aria-label={t('Im PDF suchen')}
                onChange={(e) => setQuery(e.target.value)}
                onKeyDown={(e) => e.key === 'Enter' && (e.preventDefault(), step(e.shiftKey ? -1 : 1))}
              />
              <span className="muted" role="status">
                {!query.trim() ? '' : hits.length ? `${hit + 1} / ${hits.length}${searchDone ? '' : ' …'}` : searchDone ? t('Nichts gefunden') : t('Sucht…')}
              </span>
              <button className="icon-btn up" aria-label={t('Voriger Treffer')} disabled={!hits.length} onClick={() => step(-1)}><Icon name="chevron" /></button>
              <button className="icon-btn down" aria-label={t('Nächster Treffer')} disabled={!hits.length} onClick={() => step(1)}><Icon name="chevron" /></button>
            </div>
          )}
          {offered.length > 0 && (
            <div className="pdf-notice">
              <span>{offered.length === 1 ? t('In diesem PDF steckt 1 Markierung aus einem anderen Programm.') : t('In diesem PDF stecken {n} Markierungen aus einem anderen Programm.', { n: offered.length })}</span>
              <button className="btn" onClick={() => void takeOver()}>{t('Markierungen übernehmen')}</button>
              <button className="icon-btn" aria-label={t('Nicht mehr fragen')} title={t('Nicht mehr fragen')} onClick={() => (dismiss(pdf), setForeign([]))}><Icon name="x" /></button>
            </div>
          )}
          <div className="pdf-main">
            {message && (
              <div className="pdf-notice floating" role="status">
                <span>{message.text}</span>
                {message.action && <button className="btn" onClick={message.run}>{message.action}</button>}
                <button className="icon-btn" aria-label={t('Schließen')} onClick={() => setMessage(null)}><Icon name="x" /></button>
              </div>
            )}
            {panel && (
              <SidePanel
                outline={outline} highlights={highlights} current={current} doc={doc}
                onGo={fromPanel}
                onPick={(h) => (fromPanel({ page: h.page, range: parseSelection(h.selection) }), setActive(h))}
                onOpenNote={toNote}
              />
            )}
            <div className="pdf-body" ref={body} tabIndex={0} onScroll={onScroll} aria-label={title}>
              {error ? <p className="error-text">{error}</p> : !doc && <p className="muted">{t('Lädt…')}</p>}
              {doc && room.width > 0 && (
                <div className="pdf-sheets" style={{ height: total, width: Math.max(width + 2 * GAP, room.width) }}>
                  {Array.from({ length: last - first + 1 }, (_, i) => first + i).map((p) => (
                    <div key={p} className="pdf-slot" style={{ top: tops[p], left: Math.max(GAP, (room.width - width) / 2) }}>
                      <PageView
                        pdf={pdf} doc={doc} number={p} width={width} height={heights[p]} near
                        highlights={byPage.get(p) ?? NO_HIGHLIGHTS} target={goal?.page === p ? goal : null}
                        found={searching ? (hitsByPage.get(p) ?? NO_RANGES) : NO_RANGES}
                        foundNow={hits[hit]?.page === p ? (hitsByPage.get(p) ?? []).indexOf(hits[hit].range) : -1}
                        version={versions[p] ?? 0} active={active}
                        onSize={onSize} onReady={onReady} onPick={setActive} hint={scanHint(p)}
                      />
                    </div>
                  ))}
                </div>
              )}
            </div>
            {active && !dialog && (
              <HighlightSheet
                key={`${active.page}:${active.selection}`} highlight={active}
                onChange={async (what) => {
                  const now = await change(() => pdfApi.change(pdf, active, what))
                  const same = now?.items.find((h) => samePlace(h, active))
                  if (same) setActive((a) => (a && samePlace(a, same) ? same : a))
                  return !!now
                }}
                onCard={() => setDialog({ kind: 'card', quote: { ...active, color: toColor(active.color) } })}
                onNote={() => setDialog({ kind: 'note', quote: { ...active, color: toColor(active.color) } })}
                onRemove={() => void removeHighlight(active)} onClose={() => setActive(null)}
              />
            )}
          </div>
          {phone && toolbar}
        </div>
      </div>
      {!phone && toolbar}
      {dialog?.kind === 'card' && (
        <CardDialog
          pdf={pdf} title={title} quote={dialog.quote} notes={notes}
          onClose={() => setDialog(null)}
          onSaved={(id) => {
            setDialog(null)
            unselect()
            void reload().catch(() => {})
            onChanged()
            setMessage({ text: t('Karte gespeichert.'), action: t('Notiz öffnen'), run: () => toNote(id) })
          }}
        />
      )}
      {dialog?.kind === 'note' && (
        <NotePicker
          notes={notes} heading={t('In welche Notiz?')}
          onClose={() => setDialog(null)}
          onPick={async (id) => {
            await pdfApi.insert(pdf, id, dialog.quote)
            setDialog(null)
            unselect()
            onChanged()
            setMessage({ text: t('Als Zitat eingefügt.'), action: t('Notiz öffnen'), run: () => toNote(id) })
          }}
        />
      )}
    </>
  )
}

function PageInput({ page, total, onGo }: { page: number; total: number; onGo: (page: number) => void }) {
  const [typed, setTyped] = useState<string | null>(null)
  const go = () => {
    if (typed && Number(typed)) onGo(Number(typed))
    setTyped(null)
  }
  return (
    <span className="pdf-page-input">
      <input
        value={typed ?? page} inputMode="numeric" aria-label={t('Seite')} style={{ width: `${Math.max(2, String(total).length) + 1.2}ch` }}
        onFocus={(e) => e.target.select()} onChange={(e) => setTyped(e.target.value.replace(/\D/g, '').slice(0, 5))} onBlur={go}
        onKeyDown={(e) => e.key === 'Enter' && e.currentTarget.blur()}
      />
      / {total}
    </span>
  )
}
