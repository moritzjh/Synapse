import { lazy, Suspense, useEffect, useState } from 'react'
import type { NoteSummary } from '../api'
import { t } from '../i18n'

const Viewer = lazy(() => import('../pdf/Viewer'))

export interface PdfTarget {
  url: string
  title: string
  /** without one it goes on where reading stopped */
  page?: number
  /** the exact place on the page, see pdf/text.ts */
  selection?: string
  /** marked on the page, if there is no exact place */
  text?: string
}

const OPEN = 'synapse:pdf'

/** Shows a PDF at a page, from anywhere in the app. */
export const openPdf = (target: PdfTarget) => window.dispatchEvent(new CustomEvent<PdfTarget>(OPEN, { detail: target }))

/** "/uploads/x.pdf#page=5&selection=…" as a target; null for every other address. */
export function pdfTarget(href: string, title: string): PdfTarget | null {
  let url: URL
  try {
    url = new URL(href, location.origin)
    decodeURIComponent(url.pathname)
  } catch {
    return null
  }
  if (url.origin !== location.origin || !/^\/uploads\/[^/]+\.pdf$/i.test(url.pathname)) return null
  const part = new URLSearchParams(url.hash.slice(1))
  return { url: url.pathname, title: title.trim() || 'PDF', page: Number(/^\d{1,5}$/.exec(part.get('page') ?? '')?.[0]) || undefined, selection: part.get('selection') ?? undefined }
}

interface Props {
  notes: NoteSummary[]
  onOpenNote: (id: number) => void
  onSettings: () => void
  onChanged: () => void
}

/** Once in the app: opens links to PDFs of the vault ("Skript, Seite 5") in the viewer. */
export function PdfLinks(props: Props) {
  const [target, setTarget] = useState<PdfTarget | null>(null)
  useEffect(() => {
    // the viewer is loaded when it is needed, which does not work without a connection
    const show = (to: PdfTarget) => import('../pdf/Viewer').then(() => setTarget(to), () => alert(t('Das geht erst wieder mit Verbindung.')))
    const onOpen = (e: Event) => void show((e as CustomEvent<PdfTarget>).detail)
    const onClick = (e: MouseEvent) => {
      const a = e.target instanceof Element ? e.target.closest('a[href]') : null
      if (!(a instanceof HTMLAnchorElement) || e.button !== 0 || a.closest('.pdf-viewer')) return
      const to = pdfTarget(a.href, a.textContent ?? '')
      if (!to) return
      e.preventDefault()
      void show(to)
    }
    window.addEventListener(OPEN, onOpen)
    document.addEventListener('click', onClick)
    return () => {
      window.removeEventListener(OPEN, onOpen)
      document.removeEventListener('click', onClick)
    }
  }, [])
  return target && <Suspense fallback={null}><Viewer key={target.url} target={target} {...props} onClose={() => setTarget(null)} /></Suspense>
}
