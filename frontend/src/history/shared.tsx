import { useBack } from '../back'
import { Suspense, useEffect, useRef, useState, type ReactNode } from 'react'
import type { Doc } from '../editor/doc'
import { locale, t } from '../i18n'
import { later } from '../later'

const RichEditor = later(() => import('../editor/RichEditor'))

const dayFmt = new Intl.DateTimeFormat(locale, { weekday: 'long', day: 'numeric', month: 'long' })
const yearFmt = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'long', year: 'numeric' })
const timeFmt = new Intl.DateTimeFormat(locale, { hour: '2-digit', minute: '2-digit' })

export const timeOf = (ms: number) => timeFmt.format(ms)

export function dayOf(ms: number): string {
  const d = new Date(ms)
  const now = new Date()
  const days = Math.round((new Date(now).setHours(0, 0, 0, 0) - new Date(d).setHours(0, 0, 0, 0)) / 86_400_000)
  if (days === 0) return t('Heute')
  if (days === 1) return t('Gestern')
  return d.getFullYear() === now.getFullYear() ? dayFmt.format(d) : yearFmt.format(d)
}

/** The note as it looked, not editable. */
export function Preview({ doc }: { doc: Doc }) {
  return (
    <Suspense><RichEditor
      readOnly
      initial={doc}
      onChange={() => {}}
      onOpenLink={() => {}}
      onOpenNote={() => {}}
      onCreateSubpage={() => Promise.reject(new Error('read only'))}
      getNotes={() => []}
      templates={{ getTemplates: () => [], renderTemplate: async () => [], setUpTemplates: () => {} }}
    /></Suspense>
  )
}

/** Large window over the page. Escape closes it and the focus returns to where it was. */
export function Dialog({ label, onClose, children }: { label: string; onClose: () => void; children: ReactNode }) {
  const box = useRef<HTMLDivElement>(null)
  const close = useRef(onClose)
  close.current = onClose
  useBack(onClose)
  useEffect(() => {
    const before = document.activeElement as HTMLElement | null
    box.current?.focus()
    const onKey = (e: KeyboardEvent) => {
      if (e.key === 'Escape') close.current()
      if (e.key !== 'Tab' || !box.current) return
      const all = [...box.current.querySelectorAll<HTMLElement>('button:not(:disabled), a[href], input, textarea, select, summary')].filter((x) => x.offsetParent)
      const edge = e.shiftKey ? all[0] : all[all.length - 1]
      if (all.length && (document.activeElement === edge || (e.shiftKey && document.activeElement === box.current))) {
        e.preventDefault()
        ;(e.shiftKey ? all[all.length - 1] : all[0]).focus()
      }
    }
    window.addEventListener('keydown', onKey)
    return () => {
      window.removeEventListener('keydown', onKey)
      before?.focus?.()
    }
  }, [])
  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div className="modal hist" role="dialog" aria-modal="true" aria-label={label} tabIndex={-1} ref={box}>
        {children}
      </div>
    </div>
  )
}

export function CopyButton({ text, label = t('Text kopieren'), small }: { text: () => string; label?: string; small?: boolean }) {
  const [copied, setCopied] = useState(false)
  const copy = async () => {
    try {
      await navigator.clipboard.writeText(text())
    } catch {
      // without HTTPS (another device in the network) only the old way works
      const el = document.createElement('textarea')
      el.value = text()
      el.style.position = 'fixed'
      el.style.opacity = '0'
      document.body.append(el)
      el.select()
      document.execCommand('copy')
      el.remove()
    }
    setCopied(true)
    setTimeout(() => setCopied(false), 1800)
  }
  return <button className={small ? 'btn small' : 'btn'} onClick={copy}>{copied ? t('Kopiert') : label}</button>
}
