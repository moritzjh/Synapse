import MoreMenu from '../components/MoreMenu'
import BarEnd from '../components/BarEnd'
import { usePhone } from '../useMedia'
import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import { api, titleOf } from '../api'
import { Icon, type IconName } from '../components/Icons'
import { fuzzy } from '../components/search'
import { toDoc, type Doc } from '../editor/doc'
import { trashApi } from '../history/api'
import { docPlainText } from '../history/diff'
import { Preview } from '../history/shared'
import { t } from '../i18n'
import { brainApi, CATEGORIES, CATEGORY_ONE, refreshBrain, useBrain, type BrainOn, type Category, type Suggestion } from './api'

interface Props {
  onOpenNote: (id: number) => void
  onBack: () => void
  onChanged: () => Promise<void> | void
}

interface Target {
  key: string
  name: string
  detail: string
  icon: IconName
  /** why it is suggested */
  because?: string
  folder: string
  /** does not exist yet */
  create?: Category
}

const parentOf = (path: string) => path.split('/').slice(0, -1).join('/')

function targetsFor(brain: BrainOn, suggestions: Suggestion[], query: string): Target[] {
  const q = query.trim()
  const icon = (kind: Category): IconName => (kind === 'projects' ? 'target' : kind === 'archive' ? 'archive' : 'folder')
  const all: Target[] = [
    ...(['projects', 'areas', 'resources'] as const).flatMap((kind) => brain[kind].map((i) => ({ key: i.path, name: i.name, detail: CATEGORY_ONE[kind], icon: icon(kind), folder: i.path }))),
    ...CATEGORIES.map((kind) => ({
      key: `home:${kind}`, name: brain.homes[kind], detail: kind === 'archive' ? t('aufheben, aber nicht mehr aktiv') : t('direkt in diesen Ordner'), icon: icon(kind), folder: brain.homes[kind],
    })),
  ]
  if (!q) {
    const first = suggestions.map((s) => ({ ...all.find((x) => x.key === s.path)!, because: s.because })).filter((x) => x.key)
    return [...first, ...all.filter((x) => !first.some((f) => f.key === x.key))]
  }
  const found = all.map((x, i) => ({ x, i, s: fuzzy(q, x.name) })).filter((r) => r.s > 0).sort((a, b) => b.s - a.s || a.i - b.i).map((r) => r.x)
  const name = q.replace(/[/\\]/g, '-')
  if (all.some((x) => x.name.toLowerCase() === name.toLowerCase())) return found
  return [
    ...found,
    ...(['projects', 'areas', 'resources'] as const).map((kind) => ({
      key: `new:${kind}`, name: kind === 'projects' ? t('Neues Projekt „{name}“', { name }) : kind === 'areas' ? t('Neuer Bereich „{name}“', { name }) : t('Neue Ressource „{name}“', { name }),
      detail: '', icon: 'plus' as const, folder: `${brain.homes[kind]}/${name}`, create: kind,
    })),
  ]
}

/** The inbox one note at a time: read it, say where it belongs, next. */
export default function InboxPage({ onOpenNote, onBack, onChanged }: Props) {
  const brain = useBrain()
  const [skipped, setSkipped] = useState<number[]>([]) // looked at and left for later, oldest first
  const [doc, setDoc] = useState<{ id: number; doc: Doc } | null>(null)
  const [suggestions, setSuggestions] = useState<{ id: number; list: Suggestion[] }>({ id: 0, list: [] })
  const [query, setQuery] = useState('')
  const [picked, setPicked] = useState(0)
  const [undo, setUndo] = useState<{ text: string; run: () => Promise<unknown> } | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)
  const [done, setDone] = useState(0)
  const field = useRef<HTMLInputElement>(null)
  const phone = usePhone()
  const listRef = useRef<HTMLUListElement>(null)

  const inbox = useMemo(() => (brain.on ? brain.inbox : []), [brain])
  useEffect(() => void refreshBrain(), [])
  const waiting = inbox.filter((n) => !skipped.includes(n.id))
  const note = waiting[0]
  const id = note?.id

  useEffect(() => {
    setQuery('')
    setPicked(0)
    if (!id) return
    let stale = false
    api.getNote(id).then((n) => !stale && setDoc({ id, doc: toDoc(n.content) })).catch(() => !stale && setError(t('Die Notiz konnte nicht geladen werden.')))
    brainApi.suggest(id).then((list) => !stale && setSuggestions({ id, list })).catch(() => {})
    return () => {
      stale = true
    }
  }, [id])

  const targets = useMemo(() => (brain.on ? targetsFor(brain, suggestions.id === id ? suggestions.list : [], query) : []), [brain, suggestions, id, query])
  // the list changes when the suggestions arrive: what was picked by hand stays picked
  const pickedKey = useRef('')
  useEffect(() => {
    const at = picked > 0 ? targets.findIndex((x) => x.key === pickedKey.current) : 0
    setPicked(Math.max(0, at))
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [targets])
  const pick = (i: number) => {
    const at = Math.max(0, Math.min(targets.length - 1, i))
    pickedKey.current = targets[at]?.key ?? ''
    setPicked(at)
  }
  useEffect(() => void listRef.current?.children[picked]?.scrollIntoView({ block: 'nearest' }), [picked])

  const run = useCallback(async (job: () => Promise<void>) => {
    setBusy(true)
    setError(null)
    try {
      await job()
    } catch (e) {
      setError((e as Error).message)
    }
    await Promise.all([refreshBrain(), onChanged()])
    setBusy(false)
    if (!window.matchMedia('(pointer: coarse)').matches) field.current?.focus()
  }, [onChanged])

  const moveTo = (target: Target) =>
    note && !busy &&
    run(async () => {
      if (target.create === 'projects') await brainApi.createProject({ name: target.folder.slice(target.folder.lastIndexOf('/') + 1), goal: '', due: '' })
      else if (target.create) await api.createFolder(target.folder)
      await api.moveNote(note.id, target.folder)
      setDone((n) => n + 1)
      setUndo({
        text: t('„{title}“ liegt jetzt in „{folder}“.', { title: titleOf(note.title), folder: target.folder.split('/').join(' › ') }),
        run: async () => {
          await api.moveNote(note.id, parentOf(note.path))
          setDone((n) => n - 1)
        },
      })
    })
  const remove = () =>
    note && !busy &&
    run(async () => {
      const before = new Set((await trashApi.list()).map((e) => e.key))
      await api.deleteNote(note.id)
      setDone((n) => n + 1)
      setUndo({
        text: t('„{title}“ liegt im Papierkorb.', { title: titleOf(note.title) }),
        run: async () => {
          const keys = (await trashApi.list()).filter((e) => !before.has(e.key) && e.title === note.title).map((e) => e.key)
          const r = await trashApi.restore(keys.slice(0, 1))
          if (!r.restored.length) throw new Error(t('Das hat nicht geklappt. Die Notiz liegt noch im Papierkorb.'))
          setDone((n) => n - 1)
        },
      })
    })
  const skip = () => id && setSkipped((s) => [...s, id])
  const back = () => skipped.length > 0 && setSkipped((s) => s.slice(0, -1))
  const takeBack = () => {
    if (!undo || busy) return
    const job = undo.run
    setUndo(null)
    void run(async () => void (await job()))
  }

  if (!brain.on) return <div className="empty-state"><p>{t('Das zweite Gehirn ist ausgeschaltet.')}</p></div>

  const total = inbox.length
  return (
    <div className="brain-sort">
      {note && <BarEnd><span className="muted">{t('noch {n}', { n: waiting.length })}</span></BarEnd>}
      {!phone && <header>
        <button className="icon-btn" title={t('Zurück')} aria-label={t('Zurück')} onClick={onBack}><Icon name="back" /></button>
        <h1>{t('Eingang sortieren')}</h1>
        {note && <span className="muted">{waiting.length === 1 ? t('noch 1') : t('noch {n}', { n: waiting.length })}</span>}
      </header>}
      {undo && (
        <div className="trash-message" role="status">
          <span>{undo.text}</span>
          <button className="btn small" disabled={busy} onClick={takeBack}>{t('Rückgängig')}</button>
        </div>
      )}
      {error && <p className="error-text" role="alert">{error}</p>}
      {!note ? (
        <div className="hist-empty">
          <Icon name="inbox" />
          <p>{total ? t('Alles angesehen.') : t('Der Eingang ist leer')}</p>
          {done > 0 && <p className="muted">{done === 1 ? t('1 Notiz einsortiert.') : t('{n} Notizen einsortiert.', { n: done })}</p>}
          <p className="brain-end">
            {total > 0 && <button className="btn" onClick={() => setSkipped([])}>{total === 1 ? t('1 übersprungene Notiz ansehen') : t('{n} übersprungene Notizen ansehen', { n: total })}</button>}
            <button className="btn primary" onClick={onBack}>{t('Zur Übersicht')}</button>
          </p>
        </div>
      ) : (
        <div className="brain-sort-body">
          <article className="hist-text" tabIndex={0} aria-label={titleOf(note.title)}>
            <h2>{titleOf(note.title)}</h2>
            {doc?.id === note.id && (docPlainText(doc.doc).trim() ? <Preview key={note.id} doc={doc.doc} /> : <p className="muted">{t('Nur dieser Titel, sonst kein Text.')}</p>)}
          </article>
          <aside>
            <input
              ref={field}
              className="text-input"
              autoFocus={!window.matchMedia('(pointer: coarse)').matches}
              role="combobox" aria-expanded aria-controls="brain-targets" aria-activedescendant={`brain-target-${picked}`}
              value={query}
              maxLength={100}
              placeholder={t('Wohin gehört das?')}
              aria-label={t('Wohin gehört das?')}
              onChange={(e) => setQuery(e.target.value)}
              onKeyDown={(e) => {
                if (e.nativeEvent.isComposing) return
                const mod = e.ctrlKey || e.metaKey
                const act =
                  e.key === 'ArrowDown' ? () => pick(picked + 1)
                  : e.key === 'ArrowUp' ? () => pick(picked - 1)
                  : e.key === 'Enter' ? () => !e.repeat && targets[picked] && moveTo(targets[picked])
                  : e.key === 'Escape' ? () => (query ? setQuery('') : onBack())
                  : query ? null // the rest only while nothing is typed, there the keys edit the text
                  : e.key === 'Delete' ? () => !e.repeat && remove()
                  : e.key === 'ArrowRight' ? skip
                  : e.key === 'ArrowLeft' ? back
                  : mod && e.key.toLowerCase() === 'z' ? takeBack
                  : null
                if (!act) return
                e.preventDefault()
                act()
              }}
            />
            <ul id="brain-targets" role="listbox" ref={listRef}>
              {targets.map((x, i) => (
                <li key={x.key} id={`brain-target-${i}`} role="option" aria-selected={i === picked} className={i === picked ? 'on' : ''} onMouseMove={() => i !== picked && pick(i)} onClick={() => moveTo(x)}>
                  <Icon name={x.icon} />
                  <span>
                    <b>{x.name}</b>
                    <small>{x.because !== undefined ? t('Vorschlag, dort liegt „{title}“', { title: titleOf(x.because) }) : x.detail}</small>
                  </span>
                </li>
              ))}
            </ul>
            <footer>
              <button className="btn" onClick={skip}>{t('Später')} <kbd>→</kbd></button>
              {phone ? (
                <MoreMenu items={[
                  { icon: 'edit', label: t('Bearbeiten'), run: () => onOpenNote(note.id) },
                  { icon: 'trash', label: t('Löschen'), danger: true, run: () => void remove() },
                ]} />
              ) : <><button className="btn" onClick={() => onOpenNote(note.id)}>{t('Bearbeiten')}</button>
              <button className="btn danger" disabled={busy} onClick={remove}><Icon name="trash" /> {t('Löschen')} <kbd>{t('Entf')}</kbd></button></>}
            </footer>
          </aside>
        </div>
      )}
    </div>
  )
}
