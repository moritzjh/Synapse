import { useBack } from '../back'
import { useEffect, useMemo, useRef, useState } from 'react'
import { titleOf, type Tree } from '../api'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { type PdfSource, type Scope } from './api'
import { useDialog } from '../components/useDialog'

interface Props {
  tree: Tree
  pdfs: PdfSource[]
  scope: Scope
  /** what is being read right now, by file name */
  reading: Record<string, string>
  onChange: (s: Scope) => void
  onAddPdf: (files: File[]) => Promise<void>
  onClose: () => void
  /** what the sources are picked for, a search if not given */
  heading?: string
}

const MAX_SHOWN = 200 // a list to pick from, not the whole vault; the search field finds the rest

/** "Alle Notizen und PDFs", "Biologie + 2 weitere" */
export function scopeLabel(scope: Scope, tree: Tree, pdfs: PdfSource[]): string {
  const names = [
    ...(scope?.folders ?? []).map((f) => f.split('/').pop()!),
    ...(scope?.pdfs ?? []).map((p) => pdfs.find((x) => x.name === p)?.title ?? p),
    ...(scope?.notes ?? []).map((id) => titleOf(tree.notes.find((n) => n.id === id)?.title ?? '')),
  ]
  if (!names.length) return t('Alle Notizen und PDFs')
  return names.length === 1 ? names[0] : t('{name} + {n} weitere', { name: names[0], n: names.length - 1 })
}

function pdfState(p: PdfSource, reading: Record<string, string>): string {
  if (reading[p.name]) return reading[p.name]
  if (p.status === 'new') return t('Text wird noch gelesen')
  if (p.status === 'empty') return t('Eingescannt. Die Texterkennung in den Einstellungen macht es durchsuchbar')
  if (p.status === 'unreadable') return t('Lässt sich nicht lesen (beschädigt oder mit Passwort)')
  const pages = p.pages === 1 ? t('1 Seite') : t('{n} Seiten', { n: p.pages })
  return p.empty_pages ? `${pages}, ${t('davon {n} ohne Text', { n: p.empty_pages })}` : pages
}

export default function SourcePicker({ tree, pdfs, scope, reading, onChange, onAddPdf, onClose, heading = t('Worin soll gesucht werden?') }: Props) {
  const [query, setQuery] = useState('')
  const [error, setError] = useState<string | null>(null)
  const file = useRef<HTMLInputElement>(null)
  const dialogBox = useDialog()
  useBack(onClose)
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [onClose])

  const q = query.trim().toLowerCase()
  const match = (s: string) => !q || s.toLowerCase().includes(q)
  const folders = tree.folders.filter(match)
  const shownPdfs = pdfs.filter((p) => match(p.title))
  const notes = useMemo(() => [...tree.notes].sort((a, b) => titleOf(a.title).localeCompare(titleOf(b.title))), [tree.notes])
  const found = notes.filter((n) => match(n.title) || match(n.path))

  const toggle = <K extends 'folders' | 'notes' | 'pdfs'>(kind: K, id: string | number) => {
    const now = (scope?.[kind] ?? []) as (string | number)[]
    const next = { ...scope, [kind]: now.includes(id) ? now.filter((x) => x !== id) : [...now, id] } as NonNullable<Scope>
    onChange(next.folders?.length || next.notes?.length || next.pdfs?.length ? next : null)
  }
  const row = (kind: 'folders' | 'notes' | 'pdfs', id: string | number, name: string, detail?: string, disabled?: boolean, icon: 'folder' | 'note' | 'text' = 'note') => (
    <label key={`${kind}:${id}`} className={`ask-pick ${disabled ? 'off' : ''}`}>
      <input type="checkbox" disabled={disabled} checked={((scope?.[kind] ?? []) as (string | number)[]).includes(id)} onChange={() => toggle(kind, id)} />
      <Icon name={icon} />
      <span className="ask-pick-name">{name}</span>
      {detail && <span className="ask-pick-detail">{detail}</span>}
    </label>
  )
  const add = async (files: File[]) => {
    setError(null)
    try {
      await onAddPdf(files)
    } catch (e) {
      setError((e as Error).message)
    }
  }

  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div className="modal ask-picker" ref={dialogBox} role="dialog" aria-modal="true" aria-label={heading}>
        <header>
          <h2>{heading}</h2>
          <button className="icon-btn" onClick={onClose} aria-label={t('Schließen')}><Icon name="x" /></button>
        </header>
        <div className="ask-picker-top">
          <input className="text-input" autoFocus value={query} placeholder={t('Ordner, PDF oder Notiz suchen')} onChange={(e) => setQuery(e.target.value)} />
          <button className="btn" onClick={() => file.current?.click()}><Icon name="plus" /> {t('PDF hinzufügen')}</button>
          <input
            ref={file} type="file" accept="application/pdf,.pdf" multiple hidden
            onChange={(e) => {
              void add([...(e.target.files ?? [])])
              e.target.value = ''
            }}
          />
        </div>
        {error && <p className="error-text">{error}</p>}
        <div className="ask-picker-list">
          {!q && (
            <label className="ask-pick">
              <input type="checkbox" checked={!scope} onChange={() => onChange(null)} />
              <Icon name="search" />
              <span className="ask-pick-name">{t('Alle Notizen und PDFs')}</span>
            </label>
          )}
          {folders.length > 0 && <h3>{t('Ganze Ordner')}</h3>}
          {folders.map((f) => row('folders', f, f.split('/').join(' › '), undefined, false, 'folder'))}
          {shownPdfs.length > 0 && <h3>PDFs</h3>}
          {shownPdfs.map((p) => row('pdfs', p.name, p.title, pdfState(p, reading), (p.status === 'empty' || p.status === 'unreadable') && !scope?.pdfs?.includes(p.name), 'text'))}
          {found.length > 0 && <h3>{t('Einzelne Notizen')}</h3>}
          {found.slice(0, MAX_SHOWN).map((n) => row('notes', n.id, titleOf(n.title), n.path.split('/').slice(0, -1).join(' › ')))}
          {found.length > MAX_SHOWN && <p className="muted">{t('{n} weitere – tippe, um sie zu finden', { n: found.length - MAX_SHOWN })}</p>}
          {!folders.length && !shownPdfs.length && !found.length && <p className="muted">{t('Nichts gefunden')}</p>}
        </div>
        <footer>
          <button className="btn primary" onClick={onClose}>{t('Fertig')}</button>
        </footer>
      </div>
    </div>
  )
}
