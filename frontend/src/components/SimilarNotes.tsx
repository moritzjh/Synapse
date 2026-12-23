import { useState } from 'react'
import { semanticApi, titleOf, type Neighbor, type Why } from '../api'
import { t } from '../i18n'

interface Props {
  noteId: number
  notes: Neighbor[]
  /** Marked as "does not fit". */
  hidden: Neighbor[]
  onOpen: (id: number) => void
  onChanged: () => Promise<unknown>
}

/** The percentage of a note opens the two passages that are closest, and that is where it can be sorted out. */
export default function SimilarNotes({ noteId, notes, hidden, onOpen, onChanged }: Props) {
  const [open, setOpen] = useState<Neighbor | null>(null)
  const [whys, setWhys] = useState<Record<number, Why>>({})
  const [removed, setRemoved] = useState<Neighbor | null>(null)
  const [showHidden, setShowHidden] = useState(false)
  const [failed, setFailed] = useState(false)

  const explain = (n: Neighbor) => {
    setRemoved(null)
    setOpen(open?.id === n.id ? null : n)
    if (open?.id !== n.id) semanticApi.why(noteId, n.id).then((w) => setWhys((all) => ({ ...all, [n.id]: w }))).catch(() => {})
  }
  const mark = async (n: Neighbor, unlike: boolean) => {
    setFailed(false)
    try {
      await semanticApi.setUnlike(noteId, n.id, unlike)
      setOpen(null)
      setRemoved(unlike ? n : null)
      if (!unlike && hidden.length < 2) setShowHidden(false)
      await onChanged()
    } catch {
      setFailed(true)
    }
  }
  const why = open && whys[open.id]
  const others = hidden.filter((n) => n.id !== removed?.id)

  return (
    <>
      <div className="conn-list">
        {notes.map((n) => (
          <span key={n.id} className="similar-note">
            <button onClick={() => onOpen(n.id)}>{titleOf(n.title)}</button>
            <button className="score" aria-expanded={open?.id === n.id} aria-label={t('Warum ist „{title}“ ähnlich?', { title: titleOf(n.title) })} title={t('Warum ähnlich?')} onClick={() => explain(n)}>
              {Math.round(n.score * 100)}%
            </button>
          </span>
        ))}
      </div>
      {open && (
        <div className="similar-why">
          {why?.here && why.there && (
            <dl>
              <dt>{t('Hier')}</dt>
              <dd>{why.here.text}</dd>
              <dt>{titleOf(open.title)}</dt>
              <dd>{why.there.text}</dd>
            </dl>
          )}
          <button className="link-btn" onClick={() => void mark(open, true)}>{t('Passt nicht')}</button>
        </div>
      )}
      {removed && (
        <p className="similar-note-line" role="status">
          {t('„{title}“ ausgeblendet.', { title: titleOf(removed.title) })} <button className="link-btn" onClick={() => void mark(removed, false)}>{t('Rückgängig')}</button>
        </p>
      )}
      {others.length > 0 && (
        <p className="similar-note-line">
          <button className="link-btn" aria-expanded={showHidden} onClick={() => setShowHidden(!showHidden)}>{t('{n} ausgeblendet', { n: others.length })}</button>
        </p>
      )}
      {showHidden && others.map((n) => (
        <p key={n.id} className="similar-note-line">
          {titleOf(n.title)} <button className="link-btn" onClick={() => void mark(n, false)}>{t('Wieder zeigen')}</button>
        </p>
      ))}
      {failed && <p className="similar-note-line" role="alert">{t('Das hat nicht geklappt.')}</p>}
    </>
  )
}
