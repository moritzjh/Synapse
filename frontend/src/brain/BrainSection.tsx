import { useState } from 'react'
import type { Tree } from '../api'
import { t } from '../i18n'
import { brainApi, CATEGORIES, CATEGORY_NAME, CATEGORY_ONE, useBrain, type BrainOn, type Category, type Home } from './api'

/** Settings: the two optional ways of working, and which folder means what. */
export default function BrainSection({ tree, onChanged }: { tree: Tree; onChanged: () => void }) {
  const brain = useBrain()
  const [error, setError] = useState<string | null>(null)
  const set = (o: Parameters<typeof brainApi.setOptions>[0]) => {
    setError(null)
    return brainApi.setOptions(o).then(onChanged).catch((e) => setError((e as Error).message))
  }
  return (
    <section className="set-section" id="brain-settings">
      <h2>{t('Arbeitsweisen')} <span className="opt-tag">{t('optional')}</span></h2>
      <label className="brain-switch">
        <input type="checkbox" className="switch" checked={brain.on} onChange={(e) => set({ on: e.target.checked })} />
        <span><b>{t('Zweites Gehirn')}</b>{t('Gedanken schnell in einem Eingang festhalten, in Projekte, Bereiche, Ressourcen und Archiv sortieren und Notizen Schritt für Schritt auf das Wichtigste verdichten.')}</span>
      </label>
      <label className="brain-switch">
        <input type="checkbox" className="switch" checked={brain.wiki} onChange={(e) => set({ wiki: e.target.checked })} />
        <span><b>{t('KI-Wiki')}</b>{t('Deine KI schlägt aus Quellen, die du auswählst, verlinkte Wiki-Seiten vor und hält sie aktuell; du nimmst jede Änderung selbst an.')}</span>
      </label>
      {error && <p className="error-text" role="alert">{error}</p>}
      {brain.on && <Folders key={JSON.stringify(brain.homes)} brain={brain} tree={tree} onSet={set} />}
    </section>
  )
}

const MAX_SHOWN = 100

function Folders({ brain, tree, onSet }: { brain: BrainOn; tree: Tree; onSet: (o: Parameters<typeof brainApi.setOptions>[0]) => Promise<unknown> }) {
  const [homes, setHomes] = useState(brain.homes)
  const [query, setQuery] = useState('')
  const label: Record<Home, string> = { inbox: t('Eingang'), ...CATEGORY_NAME }
  const all = Object.values(brain.homes)
  const paths = new Set(tree.notes.map((n) => n.path.replace(/\.md$/, '')))
  // folders that do not get their category from where they are; folders of subpages are part of a note
  const own = tree.folders.filter((f) => !paths.has(f) && !all.includes(f) && !all.some((h) => f.split('/').slice(0, -1).join('/') === h && h !== brain.homes.inbox))
  const shown = own.filter((f) => f.toLowerCase().includes(query.trim().toLowerCase()))
  const assign = (path: string, kind: Category | '') => {
    const next = { ...brain.folders }
    if (kind) next[path] = kind
    else delete next[path]
    void onSet({ folders: next })
  }
  return (
    <>
      <details className="brain-folders">
        <summary>{t('Vorhandene Ordner zuordnen')}</summary>
        <p className="muted">{t('Die Ordner bleiben, wo sie sind. Sie erscheinen nur in der Übersicht unter der gewählten Art.')}</p>
        {own.length > 12 && <input className="text-input" value={query} placeholder={t('Ordner suchen')} aria-label={t('Ordner suchen')} onChange={(e) => setQuery(e.target.value)} />}
        {own.length === 0 && <p className="muted">{t('Es gibt keine weiteren Ordner.')}</p>}
        <ul>
          {shown.slice(0, MAX_SHOWN).map((f) => (
            <li key={f}>
              <label>
                <span>{f.split('/').join(' › ')}</span>
                <select className="text-input" value={brain.folders[f] ?? ''} onChange={(e) => assign(f, e.target.value as Category | '')}>
                  <option value="">{t('keine Zuordnung')}</option>
                  {CATEGORIES.map((c) => <option key={c} value={c}>{CATEGORY_ONE[c]}</option>)}
                </select>
              </label>
            </li>
          ))}
        </ul>
        {shown.length > MAX_SHOWN && <p className="muted">{t('{n} weitere – tippe, um sie zu finden', { n: shown.length - MAX_SHOWN })}</p>}
      </details>
      <details className="brain-folders">
        <summary>{t('Namen der fünf Ordner')}</summary>
        <p className="muted">{t('Ein Ordner wird erst angelegt, wenn etwas hineinkommt. Eine Änderung hier verschiebt nichts, sie sagt nur, welcher Ordner gemeint ist.')}</p>
        <div className="set-grid">
          {(['inbox', ...CATEGORIES] as Home[]).map((h) => (
            <label className="field" key={h}>
              {label[h]}
              <input className="text-input" list="brain-folder-names" maxLength={300} value={homes[h]} onChange={(e) => setHomes({ ...homes, [h]: e.target.value })} />
            </label>
          ))}
        </div>
        <datalist id="brain-folder-names">{tree.folders.slice(0, 300).map((f) => <option key={f} value={f} />)}</datalist>
        <div className="set-row">
          <button className="btn primary" disabled={JSON.stringify(homes) === JSON.stringify(brain.homes)} onClick={() => onSet({ homes })}>{t('Speichern')}</button>
        </div>
      </details>
    </>
  )
}
