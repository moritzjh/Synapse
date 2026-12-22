import MoreMenu from '../components/MoreMenu'
import BarEnd from '../components/BarEnd'
import { usePhone } from '../useMedia'
import { useCallback, useEffect, useState } from 'react'
import { getSession } from '../auth'
import { titleOf } from '../api'
import { Icon } from '../components/Icons'
import { toDoc, type Doc } from '../editor/doc'
import { t } from '../i18n'
import { trashApi, type TrashEntry } from './api'
import { docPlainText } from './diff'
import { CopyButton, dayOf, Dialog, Preview, timeOf } from './shared'

interface Group {
  key: string
  /** Name of a folder that was deleted as a whole; "" = single note */
  folder: string
  items: TrashEntry[]
}

const countLabel = (n: number) => (n === 1 ? t('1 Notiz') : t('{n} Notizen', { n }))

/** Deleted notes: look at them, bring them back, or remove them for good. */
export default function Trash({ onChanged, onOpenNote }: { onChanged: () => void; onOpenNote: (id: number) => void }) {
  const [entries, setEntries] = useState<TrashEntry[] | null>(null)
  const [viewing, setViewing] = useState<{ entry: TrashEntry; doc: Doc | null } | null>(null)
  const [message, setMessage] = useState<{ text: string; open?: number } | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)
  const [mayPurge, setMayPurge] = useState(false)

  const phone = usePhone()

  const load = useCallback(
    () => trashApi.list().then(setEntries).catch(() => setError(t('Der Papierkorb konnte nicht geladen werden.'))),
    [],
  )
  useEffect(() => {
    load()
    getSession().then((s) => setMayPurge(s.manage)).catch(() => {})
  }, [load])

  const run = async (job: () => Promise<void>) => {
    setBusy(true)
    setError(null)
    setMessage(null)
    try {
      await job()
    } catch {
      setError(t('Das hat nicht geklappt. Versuche es noch einmal.'))
    }
    await load()
    setBusy(false)
  }

  const restore = (items: TrashEntry[]) =>
    run(async () => {
      const r = await trashApi.restore(items.map((e) => e.key))
      setViewing(null)
      if (r.failed) setError(r.failed === 1 ? t('1 Notiz konnte nicht wiederhergestellt werden.') : t('{n} Notizen konnten nicht wiederhergestellt werden.', { n: r.failed }))
      if (r.restored.length + r.canvases)
        setMessage({
          text: items.length === 1 ? t('„{title}“ ist wieder da.', { title: titleOf(items[0].title) }) : t('{n} Notizen sind wieder da.', { n: r.restored.length + r.canvases }),
          open: r.restored.length === 1 ? r.restored[0] : undefined,
        })
      onChanged()
    })

  const purge = (keys: string[] | 'all', question: string) => {
    if (confirm(question)) run(async () => void (await trashApi.purge(keys)))
  }

  const purgeAll = () => purge('all', t('Alles im Papierkorb endgültig löschen? Das lässt sich nicht rückgängig machen.'))
  const purgeOne = (e: TrashEntry) => purge([e.key], t('„{title}“ endgültig löschen? Das lässt sich nicht rückgängig machen.', { title: titleOf(e.title) }))

  const view = (entry: TrashEntry) => {
    setViewing({ entry, doc: null })
    trashApi
      .get(entry.key)
      .then((e) => setViewing((v) => (v?.entry.key === entry.key ? { entry, doc: toDoc(e.content) } : v)))
      .catch(() => {
        setViewing(null)
        setError(t('Diese Notiz konnte nicht geladen werden.'))
      })
  }

  const groups: Group[] = []
  for (const e of entries ?? []) {
    const last = groups[groups.length - 1]
    if (e.batch && last?.key === e.batch) last.items.push(e)
    else groups.push({ key: e.batch || e.key, folder: e.batch_name, items: [e] })
  }

  const row = (e: TrashEntry, inFolder: boolean) => (
    <li key={e.key}>
      <button className="trash-name" disabled={e.kind === 'canvas'} onClick={() => view(e)}>
        <Icon name={e.kind === 'canvas' ? 'canvas' : 'note'} />
        <span>{titleOf(e.title)}</span>
        <small>{inFolder ? '' : [e.folder, `${dayOf(e.at)}, ${timeOf(e.at)}`].filter(Boolean).join(' · ')}</small>
      </button>
      {phone && (
        <MoreMenu label={t('Mehr zu „{title}“', { title: titleOf(e.title) })} items={[
          { icon: 'undo', label: t('Wiederherstellen'), run: () => void restore([e]) },
          mayPurge && { icon: 'trash', label: t('Endgültig löschen'), danger: true, run: () => purgeOne(e) },
        ]} />
      )}
      {!phone && <button className="btn small" disabled={busy} onClick={() => restore([e])}>{t('Wiederherstellen')}</button>}
      {!phone && mayPurge && (
        <button
          className="icon-btn"
          title={t('Endgültig löschen')}
          disabled={busy}
          onClick={() => purgeOne(e)}
        >
          <Icon name="x" />
        </button>
      )}
    </li>
  )

  return (
    <div className="scroll">
      {mayPurge && !!entries?.length && <BarEnd><MoreMenu items={[{ icon: 'trash', label: t('Papierkorb leeren'), danger: true, run: purgeAll }]} /></BarEnd>}
      <div className="page trash-page">
        <div className="trash-head">
          <h1 className="page-title">{t('Papierkorb')}</h1>
          {mayPurge && !!entries?.length && (
            <button className="btn ghost danger" disabled={busy} onClick={purgeAll}>
              {t('Papierkorb leeren')}
            </button>
          )}
        </div>
        {message && (
          <div className="trash-message" role="status">
            {message.text}
            {message.open !== undefined && <button className="btn small" onClick={() => onOpenNote(message.open!)}>{t('Öffnen')}</button>}
          </div>
        )}
        {error && <p className="error-text" role="alert">{error}</p>}
        {entries?.length === 0 && (
          <div className="hist-empty">
            <Icon name="trash" />
            <p>{t('Der Papierkorb ist leer.')}</p>
            <p className="muted">{t('Gelöschte Notizen kannst du hier zurückholen.')}</p>
          </div>
        )}
        {groups.map((g) =>
          g.folder ? (
            <section key={g.key} className="trash-folder">
              <div>
                <Icon name="folder" />
                <b>{g.folder}</b>
                <small>{countLabel(g.items.length)} · {dayOf(g.items[0].at)}, {timeOf(g.items[0].at)}</small>
                <button className="btn small" disabled={busy} onClick={() => restore(g.items)}>{t('Alle wiederherstellen')}</button>
              </div>
              <ul className="trash-list">{g.items.map((e) => row(e, true))}</ul>
            </section>
          ) : (
            <ul key={g.key} className="trash-list">{row(g.items[0], false)}</ul>
          ),
        )}
      </div>
      {viewing && (
        <Dialog label={titleOf(viewing.entry.title)} onClose={() => setViewing(null)}>
          <header>
            <h2>{titleOf(viewing.entry.title)}</h2>
            <button className="icon-btn" title={t('Schließen')} onClick={() => setViewing(null)}><Icon name="x" /></button>
          </header>
          <div className="hist-detail">
            <div className="hist-text" tabIndex={0}>{viewing.doc && <Preview doc={viewing.doc} />}</div>
            <div className="hist-bar">
              <span className="hist-actions">
                {viewing.doc && <CopyButton text={() => docPlainText(viewing.doc!)} />}
                <button className="btn primary" disabled={busy || !viewing.doc} onClick={() => restore([viewing.entry])}>{t('Wiederherstellen')}</button>
              </span>
            </div>
          </div>
        </Dialog>
      )}
    </div>
  )
}
