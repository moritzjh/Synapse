import { useMemo, useState } from 'react'
import { titleOf, type NoteSummary } from '../api'
import { Icon } from '../components/Icons'
import { fuzzy } from '../components/search'
import { parentOf } from '../components/tree'
import { Dialog } from '../history/shared'
import { t } from '../i18n'

/** Choose notes to put on the canvas. */
export default function PickNote({ notes, onPick, onClose }: { notes: NoteSummary[]; onPick: (notes: NoteSummary[]) => void; onClose: () => void }) {
  const [query, setQuery] = useState('')
  const [chosen, setChosen] = useState<Set<number>>(new Set())
  const list = useMemo(() => {
    const q = query.trim()
    if (!q) return [...notes].sort((a, b) => b.updated_at - a.updated_at).slice(0, 60)
    return notes.map((n) => ({ n, s: fuzzy(q, titleOf(n.title)) })).filter((x) => x.s > 0).sort((a, b) => b.s - a.s).slice(0, 60).map((x) => x.n)
  }, [notes, query])
  const toggle = (id: number) => setChosen((c) => new Set(c.has(id) ? [...c].filter((x) => x !== id) : [...c, id]))
  return (
    <Dialog label={t('Notizen auf die Leinwand legen')} onClose={onClose}>
      <header>
        <h2>{t('Notizen auf die Leinwand legen')}</h2>
        <button className="icon-btn" title={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
      </header>
      <form
        className="cv-pick"
        onSubmit={(e) => {
          e.preventDefault()
          const picked = notes.filter((n) => chosen.has(n.id))
          if (picked.length || list[0]) onPick(picked.length ? picked : [list[0]])
        }}
      >
        <input className="text-input" autoFocus value={query} placeholder={t('Notiz suchen')} aria-label={t('Notiz suchen')} onChange={(e) => setQuery(e.target.value)} />
        <div className="cv-pick-list">
          {list.map((n) => (
            <label key={n.id} className="ask-pick">
              <input type="checkbox" checked={chosen.has(n.id)} onChange={() => toggle(n.id)} />
              <span className="ask-pick-name">{titleOf(n.title)}</span>
              <span className="ask-pick-detail">{parentOf(n.path)}</span>
            </label>
          ))}
          {!list.length && <p className="muted">{t('Nichts gefunden')}</p>}
        </div>
        <div className="set-row">
          <button className="btn primary" disabled={!list.length && !chosen.size}>{chosen.size > 1 ? t('{n} Notizen hinzufügen', { n: chosen.size }) : t('Hinzufügen')}</button>
        </div>
      </form>
    </Dialog>
  )
}
