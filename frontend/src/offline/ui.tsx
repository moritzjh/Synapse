import { Suspense, useEffect, useMemo, useState } from 'react'
import { titleOf, type Tree } from '../api'
import { openCapture } from '../brain/Capture'
import { Icon } from '../components/Icons'
import { baseOf } from '../components/tree'
import { toDoc, type Doc } from '../editor/doc'
import { Dialog } from '../history/shared'
import { t } from '../i18n'
import { later } from '../later'
import { ago, inWords } from '.'
import * as outbox from './outbox'
import type { Thought } from './outbox'
import { exchange, isOurs, localImage, localNote, localQueue } from './pack'
import { canStartOffline, useOffline } from './state'

const RichEditor = later(() => import('../editor/RichEditor'))

/** One quiet line at the top while there is no connection, or something still waits to be sent. */
export function OfflineLine() {
  const state = useOffline()
  const waits = state.ratings + state.thoughts
  const [open, setOpen] = useState(false)
  // with a connection things are on their way for a moment only: nothing to tell
  const [stuck, setStuck] = useState(false)
  useEffect(() => {
    setStuck(false)
    if (state.offline || !waits) return
    const timer = setTimeout(() => setStuck(true), 20_000)
    return () => clearTimeout(timer)
  }, [state.offline, waits > 0]) // eslint-disable-line react-hooks/exhaustive-deps
  return (
    <>
      {(state.offline || stuck) && (
        <button className="offline-line" onClick={() => setOpen(true)}>
          {[state.offline && t('Ohne Verbindung'), waits > 0 && t('{what} warten', { what: inWords(state) })].filter(Boolean).join(' · ')}
        </button>
      )}
      {open && <Details onClose={() => setOpen(false)} />}
    </>
  )
}

function Details({ onClose }: { onClose: () => void }) {
  const state = useOffline()
  const [items, setItems] = useState<outbox.Item[]>([])
  const [busy, setBusy] = useState(false)
  const waits = state.ratings + state.thoughts
  useEffect(() => {
    outbox.waiting().then(setItems).catch(() => {})
  }, [waits])
  const thoughts = items.filter((i): i is Thought => i.kind === 'thought' && isOurs(i))
  const foreign = items.filter((i) => !isOurs(i))
  const own = { ratings: items.length - foreign.length - thoughts.length, thoughts: thoughts.length }
  return (
    <Dialog label={t('Verbindung')} onClose={onClose}>
      <div className="offline-details">
        <header>
          <h2>{state.offline ? t('Ohne Verbindung') : t('Wartet auf das Senden')}</h2>
          <button className="icon-btn" aria-label={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
        </header>
        {state.offline && <p>{t('Synapse ist gerade nicht erreichbar. Du kannst Karten lernen, Notizen lesen und Gedanken festhalten.')}</p>}
        {own.ratings + own.thoughts > 0 && <p>{t('Noch nicht gesendet: {what}. Das passiert von selbst, sobald Synapse wieder erreichbar ist.', { what: inWords(own) })}</p>}
        {foreign.length > 0 && (
          <p>
            {t('Zu einem anderen Notizordner gehören: {what}. Das wird gesendet, wenn er wieder geöffnet ist.', { what: inWords({ ratings: foreign.filter((i) => i.kind === 'rating').length, thoughts: foreign.filter((i) => i.kind === 'thought').length }) })}{' '}
            <button className="md-link" onClick={() => confirm(t('Wirklich löschen? Das lässt sich nicht rückgängig machen.')) && void outbox.drop(foreign)}>{t('Löschen')}</button>
          </p>
        )}
        {state.offline && !canStartOffline() && <p>{t('Lass Synapse geöffnet: Neu öffnen kannst du es hier erst wieder mit Verbindung.')}</p>}
        {thoughts.length > 0 && (
          <ul className="offline-thoughts">
            {thoughts.map((i) => (
              <li key={i.key}>
                <span>
                  {i.text}
                  {i.refused && <em className="error-text">{t('Synapse konnte das nicht annehmen. Kopiere den Text, bevor du ihn löschst.')}</em>}
                </span>
                <button className="icon-btn" title={t('Löschen')} aria-label={t('Löschen')} onClick={() => confirm(t('Diesen Gedanken löschen?')) && void outbox.drop([i])}><Icon name="trash" /></button>
              </li>
            ))}
          </ul>
        )}
        <footer>
          {state.since > 0 && <span className="muted small">{t('Stand der Notizen: {when}', { when: ago(state.since) })}</span>}
          <button
            className="btn"
            disabled={busy}
            onClick={async () => {
              setBusy(true)
              await exchange().catch(() => {})
              setBusy(false)
            }}
          >
            {busy ? t('Verbindet…') : t('Jetzt verbinden')}
          </button>
        </footer>
      </div>
    </Dialog>
  )
}

/** What a page shows that cannot work without the computer. */
export function NeedsConnection() {
  return (
    <div className="scroll">
      <div className="empty-state">
        <p>{t('Das geht erst wieder mit Verbindung.')}</p>
      </div>
    </div>
  )
}

/** The notes that are on this device: all of them (start page), or those of a folder. */
export function OfflineNotes({ tree, path = '', home, onNote, onFolder, onStudy }: { tree: Tree; path?: string; home?: boolean; onNote: (id: number) => void; onFolder: (path: string) => void; onStudy: () => void }) {
  const [due, setDue] = useState<number | null>(null)
  const state = useOffline()
  useEffect(() => {
    if (home) localQueue().then((q) => setDue(q ? q.stats.due + q.stats.new : 0)).catch(() => {})
  }, [home, state.ratings])
  const dir = path ? path + '/' : ''
  const inside = tree.notes.filter((n) => n.path.startsWith(dir))
  const folders = home ? [] : tree.folders.filter((f) => f.startsWith(dir) && !f.slice(dir.length).includes('/') && f !== path)
  const notes = home ? inside.slice(0, 20) : inside.filter((n) => !n.path.slice(dir.length).includes('/'))
  return (
    <div className="scroll">
      <div className="page offline-page">
        {!home && <h1 className="page-title">{path ? baseOf(path) : t('Notizen')}</h1>}
        {home && (
          <div className="offline-start">
            <button className="btn primary" onClick={onStudy}><Icon name="cards" /> {due ? t('Lernen ({n})', { n: due }) : t('Lernen')}</button>
            <button className="btn" onClick={openCapture}><Icon name="edit" /> {t('Gedanke festhalten')}</button>
          </div>
        )}
        {home && <h2>{t('Zuletzt geändert')}</h2>}
        <div className="offline-list">
          {folders.map((f) => <button key={f} onClick={() => onFolder(f)}><Icon name="folder" /> {baseOf(f)}</button>)}
          {notes.map((n) => <button key={n.id} onClick={() => onNote(n.id)}><Icon name="note" /> {titleOf(n.title)}</button>)}
        </div>
        {!folders.length && !notes.length && <p className="muted">{t('Hier liegt nichts auf diesem Gerät.')}</p>}
      </div>
    </div>
  )
}

/** Puts the kept pictures in place of their addresses. */
async function withImages(doc: Doc, urls: string[]): Promise<Doc> {
  const walk = async (x: unknown): Promise<unknown> => {
    if (Array.isArray(x)) return Promise.all(x.map(walk))
    if (!x || typeof x !== 'object') return x
    const out: Record<string, unknown> = {}
    for (const [k, v] of Object.entries(x)) {
      const blob = k === 'src' && typeof v === 'string' ? await localImage(v) : undefined
      if (blob) urls.push((out[k] = URL.createObjectURL(blob)) as string)
      else out[k] = await walk(v)
    }
    return out
  }
  return (await walk(doc)) as Doc
}

/** A note to read. Writing in it would mean bringing two versions together later, so that waits for the connection. */
export function OfflineNote({ id, tree, onOpenNote }: { id: number; tree: Tree; onOpenNote: (id: number) => void }) {
  const [doc, setDoc] = useState<Doc | null | undefined>(undefined)
  const note = tree.notes.find((n) => n.id === id)
  const byTitle = useMemo(() => new Map(tree.notes.map((n) => [n.title.toLowerCase(), n.id])), [tree.notes])
  useEffect(() => {
    const urls: string[] = []
    let gone = false
    localNote(id)
      .then((content) => (content === undefined ? null : withImages(toDoc(content), urls)))
      .catch(() => null)
      .then((d) => (gone ? urls.forEach((u) => URL.revokeObjectURL(u)) : setDoc(d)))
    return () => {
      gone = true
      urls.forEach((u) => URL.revokeObjectURL(u))
    }
  }, [id])
  if (doc === undefined) return <div className="scroll" />
  return (
    <div className="scroll">
      <div className="page offline-page">
        <h1 className="page-title">{titleOf(note?.title ?? '')}</h1>
        {doc ? (
          <>
            <p className="offline-hint">{t('Nur zum Lesen. Ändern kannst du die Notiz wieder, sobald Synapse erreichbar ist.')}</p>
            <Suspense><RichEditor
              readOnly
              initial={doc}
              onChange={() => {}}
              onOpenLink={(title) => {
                const target = byTitle.get(title.toLowerCase())
                if (target) onOpenNote(target)
              }}
              onOpenNote={onOpenNote}
              onCreateSubpage={() => Promise.reject(new Error('read only'))}
              getNotes={() => tree.notes}
              templates={{ getTemplates: () => [], renderTemplate: async () => [], setUpTemplates: () => {} }}
            /></Suspense>
          </>
        ) : (
          <p className="muted">{t('Diese Notiz liegt nicht auf diesem Gerät.')}</p>
        )}
      </div>
    </div>
  )
}

/** The picture of a card, from this device if it cannot be loaded. */
export function CardImage({ src, alt }: { src?: string; alt: string }) {
  const { offline } = useOffline()
  const [failed, setFailed] = useState(false)
  const [url, setUrl] = useState<string | null>(null)
  const local = offline || failed
  useEffect(() => {
    if (!local || !src) return
    let made = ''
    let gone = false
    localImage(src).then((blob) => {
      if (blob && !gone) setUrl((made = URL.createObjectURL(blob)))
    }).catch(() => {})
    return () => {
      gone = true
      if (made) URL.revokeObjectURL(made)
      setUrl(null)
    }
  }, [local, src])
  return <img src={(local && url) || src} alt={alt} onError={() => setFailed(true)} />
}

/** On the sign-in page: what this device still has to deliver. */
export function StillWaiting() {
  const state = useOffline()
  if (!(state.ratings + state.thoughts)) return null
  return (
    <p className="muted small">
      {t('Noch nicht gesendet: {what}. Nach dem Anmelden geht das von selbst.', { what: inWords(state) })}{' '}
      <button type="button" className="md-link" onClick={async () => confirm(t('Wirklich löschen? Das lässt sich nicht rückgängig machen.')) && outbox.drop(await outbox.waiting())}>{t('Löschen')}</button>
    </p>
  )
}
