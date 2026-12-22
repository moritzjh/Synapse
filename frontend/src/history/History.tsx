import { useEffect, useMemo, useState } from 'react'
import { toDoc, type Doc } from '../editor/doc'
import { Icon } from '../components/Icons'
import { useMedia } from '../useMedia'
import { t } from '../i18n'
import { historyApi, type Version } from './api'
import { compare, docPlainText, type Row } from './diff'
import { CopyButton, dayOf, Dialog, Preview, timeOf } from './shared'

const REASON: Record<string, string> = {
  file: t('Vor einer Änderung in einer anderen App'),
  ai: t('Vor einer Änderung durch die KI'),
  import: t('Vor einem Import'),
  restore: t('Vor dem Wiederherstellen'),
  removed: t('Bevor viel Text gelöscht wurde'),
  sync: t('Vor dem Synchronisieren'),
  typed: t('Hier geschrieben, während synchronisiert wurde'),
  other: t('Vor einer Änderung auf einem anderen Gerät'),
  deleted: t('Bevor die Notiz gelöscht wurde'),
}

interface Props {
  noteId: number
  title: string
  /** What the note says now. */
  current: Doc
  onClose: () => void
  onRestored: (undo: number) => void
}

/** Earlier versions of a note: look at them, compare them with the current text, bring one back. */
export default function History({ noteId, title, current, onClose, onRestored }: Props) {
  const phone = useMedia('(max-width: 720px)')
  const [versions, setVersions] = useState<Version[] | null>(null)
  const [selected, setSelected] = useState<Version | null>(null)
  const [doc, setDoc] = useState<Doc | null>(null)
  const [tab, setTab] = useState<'changes' | 'preview'>('changes')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)

  useEffect(() => {
    historyApi
      .list(noteId)
      .then((v) => {
        setVersions(v)
        if (v.length && !window.matchMedia('(max-width: 720px)').matches) setSelected(v[0])
      })
      .catch(() => setError(t('Der Verlauf konnte nicht geladen werden.')))
  }, [noteId])

  useEffect(() => {
    if (!selected) return
    let stale = false
    setDoc(null)
    setError(null)
    historyApi
      .get(noteId, selected.id)
      .then((v) => !stale && setDoc(toDoc(v.content)))
      .catch(() => !stale && setError(t('Diese Fassung konnte nicht geladen werden.')))
    return () => {
      stale = true
    }
  }, [noteId, selected])

  const restore = async () => {
    if (!selected) return
    setBusy(true)
    try {
      onRestored((await historyApi.restore(noteId, selected.id)).undo)
    } catch {
      setError(t('Das Wiederherstellen hat nicht geklappt. An der Notiz wurde nichts geändert.'))
      setBusy(false)
    }
  }

  const days = useMemo(() => {
    const out: { day: string; items: Version[] }[] = []
    for (const v of versions ?? []) {
      const day = dayOf(v.at)
      if (out[out.length - 1]?.day !== day) out.push({ day, items: [] })
      out[out.length - 1].items.push(v)
    }
    return out
  }, [versions])

  const onKeys = (e: React.KeyboardEvent) => {
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return
    e.preventDefault()
    const all = [...e.currentTarget.querySelectorAll<HTMLElement>('button')]
    all[all.indexOf(document.activeElement as HTMLElement) + (e.key === 'ArrowDown' ? 1 : -1)]?.focus()
  }

  const showList = !phone || !selected
  const showDetail = !!selected
  return (
    <Dialog label={t('Verlauf')} onClose={onClose}>
      <header>
        <h2>
          {phone && selected && (
            <button className="icon-btn" title={t('Zurück')} onClick={() => setSelected(null)}><Icon name="back" /></button>
          )}
          {phone && selected ? `${dayOf(selected.at)}, ${timeOf(selected.at)}` : <>{t('Verlauf')} <span className="muted hist-title">{title}</span></>}
        </h2>
        <button className="icon-btn" title={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
      </header>

      {versions?.length === 0 ? (
        <div className="hist-empty">
          <Icon name="history" />
          <p>{t('Noch keine früheren Fassungen.')}</p>
          <p className="muted">{t('Synapse merkt sich beim Schreiben alle paar Minuten, wie die Notiz vorher aussah, und immer bevor viel Text verschwindet.')}</p>
        </div>
      ) : (
        <div className="hist-body">
          {showList && (
            <nav className="hist-list" aria-label={t('Frühere Fassungen')} onKeyDown={onKeys}>
              {days.map(({ day, items }) => (
                <section key={day + items[0].id}>
                  <h3>{day}</h3>
                  {items.map((v) => (
                    <button key={v.id} className={v.id === selected?.id ? 'on' : ''} aria-current={v.id === selected?.id} onClick={() => setSelected(v)}>
                      <b>{timeOf(v.at)}</b>
                      {REASON[v.reason] && <span>{REASON[v.reason]}</span>}
                    </button>
                  ))}
                </section>
              ))}
            </nav>
          )}
          {showDetail && (
            <div className="hist-detail">
              <div className="hist-bar">
                <div className="seg" role="tablist">
                  <button role="tab" aria-selected={tab === 'changes'} className={tab === 'changes' ? 'on' : ''} onClick={() => setTab('changes')}>{t('Unterschiede')}</button>
                  <button role="tab" aria-selected={tab === 'preview'} className={tab === 'preview' ? 'on' : ''} onClick={() => setTab('preview')}>{t('Vorschau')}</button>
                </div>
                <span className="hist-actions">
                  {doc && <CopyButton text={() => docPlainText(doc)} />}
                  <button className="btn primary" disabled={!doc || busy} onClick={restore}>{t('Wiederherstellen')}</button>
                </span>
              </div>
              <div className="hist-text" tabIndex={0}>
                {selected.title && selected.title !== title && <p className="hist-old-title">{t('Hieß damals „{title}“', { title: selected.title })}</p>}
                {doc && (tab === 'changes' ? <Changes before={doc} after={current} /> : <Preview key={selected.id} doc={doc} />)}
              </div>
            </div>
          )}
        </div>
      )}
      {error && <p className="error-text hist-error" role="alert">{error}</p>}
    </Dialog>
  )
}

function Changes({ before, after }: { before: Doc; after: Doc }) {
  const { rows, added, removed } = useMemo(() => compare(before, after), [before, after])
  if (!rows.some((r) => r.kind === 'line' && r.parts.some((p) => p.op !== 'same')))
    return <p className="muted">{t('Der Text ist derselbe wie jetzt.')}</p>
  return (
    <>
      <p className="hist-legend">
        <del>{t('nur in dieser Fassung')}</del> {removed === 1 ? t('1 Wort') : t('{n} Wörter', { n: removed })}
        <ins>{t('seitdem dazugekommen')}</ins> {added === 1 ? t('1 Wort') : t('{n} Wörter', { n: added })}
      </p>
      {rows.map((r, i) => <DiffRow key={i} row={r} />)}
    </>
  )
}

export function DiffRow({ row }: { row: Row }) {
  const [open, setOpen] = useState(false)
  if (row.kind === 'skip') {
    if (open) return <>{row.lines.filter((l) => l.trim()).map((l, i) => <p key={i} className="hist-line">{l}</p>)}</>
    return (
      <button className="hist-skip" onClick={() => setOpen(true)}>
        {row.lines.length === 1 ? t('1 Absatz unverändert') : t('{n} Absätze unverändert', { n: row.lines.length })}
      </button>
    )
  }
  return (
    <p className="hist-line">
      {row.parts.map((p, i) => (p.op === 'same' ? p.text : p.op === 'del' ? <del key={i}>{p.text}</del> : <ins key={i}>{p.text}</ins>))}
    </p>
  )
}
