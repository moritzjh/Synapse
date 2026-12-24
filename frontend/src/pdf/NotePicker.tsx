import { useBack } from '../back'
import { useEffect, useMemo, useState } from 'react'
import { titleOf, type NoteSummary } from '../api'
import { Icon } from '../components/Icons'
import { recentNotes } from '../components/search'
import { t } from '../i18n'
import { useDialog } from '../components/useDialog'

interface Props {
  notes: NoteSummary[]
  heading: string
  onPick: (id: number) => void | Promise<void>
  onClose: () => void
}

/** Picks a note by its name, the ones opened last come first. */
export default function NotePicker({ notes, heading, onPick, onClose }: Props) {
  const [query, setQuery] = useState('')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && (e.stopPropagation(), onClose())
    window.addEventListener('keydown', esc, true)
    return () => window.removeEventListener('keydown', esc, true)
  }, [onClose])

  const dialogBox = useDialog()
  useBack(onClose)

  const found = useMemo(() => {
    const recent = recentNotes()
    const rank = (n: NoteSummary) => (recent.includes(n.id) ? recent.indexOf(n.id) : 1000)
    const q = query.trim().toLowerCase()
    return notes
      .filter((n) => !q || titleOf(n.title).toLowerCase().includes(q))
      .sort((a, b) => rank(a) - rank(b) || titleOf(a.title).localeCompare(titleOf(b.title)))
      .slice(0, 50)
  }, [notes, query])

  const pick = async (id: number) => {
    setBusy(true)
    setError(null)
    try {
      await onPick(id)
    } catch (e) {
      setError((e as Error).message)
      setBusy(false)
    }
  }
  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div className="modal ask-picker" ref={dialogBox} role="dialog" aria-modal="true" aria-label={heading}>
        <header>
          <h2>{heading}</h2>
          <button className="icon-btn" onClick={onClose} aria-label={t('Schließen')}><Icon name="x" /></button>
        </header>
        <input
          className="text-input" autoFocus value={query} placeholder={t('Notiz suchen')} aria-label={t('Notiz suchen')} onChange={(e) => setQuery(e.target.value)}
          onKeyDown={(e) => e.key === 'Enter' && found[0] && !busy && void pick(found[0].id)}
        />
        {error && <p className="error-text">{error}</p>}
        <div className="ask-picker-list">
          {found.map((n) => (
            <button key={n.id} className="ask-pick" disabled={busy} onClick={() => void pick(n.id)}>
              <Icon name="note" />
              <span className="ask-pick-name">{titleOf(n.title)}</span>
              <span className="ask-pick-detail">{n.path.split('/').slice(0, -1).join(' › ')}</span>
            </button>
          ))}
          {!found.length && <p className="muted">{t('Nichts gefunden')}</p>}
        </div>
      </div>
    </div>
  )
}
