import type { PDFDocumentProxy } from 'pdfjs-dist'
import { useState } from 'react'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import type { Highlight, Highlights } from './api'
import type { Target } from './PageView'

export interface OutlineEntry {
  title: string
  level: number
  dest: string | unknown[] | null
}

/** The table of contents a PDF brings along, flat. It comes from the file: only its text and its places inside the file are used. */
export async function outlineOf(doc: PDFDocumentProxy): Promise<OutlineEntry[]> {
  const out: OutlineEntry[] = []
  type Node = { title: string; dest: string | unknown[] | null; items?: Node[] }
  const walk = (nodes: Node[], level: number) => {
    for (const n of nodes) {
      if (out.length >= 2000) return
      const title = String(n.title ?? '').replace(/\s+/g, ' ').trim().slice(0, 300)
      if (title) out.push({ title, level, dest: n.dest })
      if (level < 6 && n.items) walk(n.items, level + 1)
    }
  }
  walk(((await doc.getOutline()) ?? []) as Node[], 0)
  return out
}

async function targetOf(doc: PDFDocumentProxy, dest: OutlineEntry['dest']): Promise<Target | null> {
  try {
    const place = typeof dest === 'string' ? await doc.getDestination(dest) : dest
    const ref = place?.[0]
    if (!ref && ref !== 0) return null
    const page = typeof ref === 'number' ? ref + 1 : (await doc.getPageIndex(ref as Parameters<PDFDocumentProxy['getPageIndex']>[0])) + 1
    // [page, /XYZ, left, top, zoom] and [page, /FitH, top]
    const how = (place?.[1] as { name?: string } | undefined)?.name
    const y = how === 'XYZ' ? place?.[3] : how === 'FitH' || how === 'FitBH' ? place?.[2] : null
    if (typeof y !== 'number') return { page }
    const view = (await doc.getPage(page)).getViewport({ scale: 1 })
    const part = view.convertToViewportPoint(0, y)[1] / view.height
    return { page, part: part >= 0 && part < 1 ? part : 0 }
  } catch {
    return null // points nowhere
  }
}

interface Props {
  doc: PDFDocumentProxy | null
  outline: OutlineEntry[]
  highlights: Highlights
  current: number
  onGo: (to: Target) => void
  onPick: (h: Highlight) => void
  onOpenNote: (id: number) => void
}

export default function SidePanel({ doc, outline, highlights, current, onGo, onPick, onOpenNote }: Props) {
  const [tab, setTab] = useState<'contents' | 'highlights'>(outline.length && !highlights.items.length ? 'contents' : 'highlights')
  return (
    <aside className="pdf-panel">
      <div className="pdf-tabs" role="tablist">
        <button role="tab" aria-selected={tab === 'contents'} onClick={() => setTab('contents')}>{t('Inhalt')}</button>
        <button role="tab" aria-selected={tab === 'highlights'} onClick={() => setTab('highlights')}>{t('Markierungen')}</button>
      </div>
      <div className="pdf-list">
        {tab === 'contents' ? (
          outline.length ? (
            outline.map((o, i) => (
              <button
                key={i} className="pdf-entry" style={{ paddingLeft: 10 + o.level * 14 }} title={o.title}
                onClick={() => doc && void targetOf(doc, o.dest).then((to) => to && onGo(to))}
              >
                {o.title}
              </button>
            ))
          ) : (
            <p className="muted">{t('Dieses PDF hat kein Inhaltsverzeichnis.')}</p>
          )
        ) : highlights.items.length ? (
          highlights.items.map((h) => (
            <button key={`${h.page}:${h.selection}`} className={`pdf-entry mark ${h.color} ${h.page === current ? 'here' : ''}`} onClick={() => onPick(h)}>
              <span className="pdf-entry-text">{h.text}</span>
              {h.comment && <span className="pdf-entry-comment">{h.comment}</span>}
              <span className="muted small">
                {t('Seite {n}', { n: h.page })}{h.cards > 0 && ` · ${h.cards === 1 ? t('1 Karte') : t('{n} Karten', { n: h.cards })}`}
              </span>
            </button>
          ))
        ) : (
          <p className="muted">{t('Noch keine Markierungen. Wähle im PDF Text aus und dann eine Farbe.')}</p>
        )}
      </div>
      {tab === 'highlights' && highlights.note_id > 0 && (
        <button className="btn pdf-open-note" title={t('Deine Markierungen stehen in einer ganz normalen Notiz.')} onClick={() => onOpenNote(highlights.note_id)}>
          <Icon name="note" /> {t('Als Notiz öffnen')}
        </button>
      )}
    </aside>
  )
}
