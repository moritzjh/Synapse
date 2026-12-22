import { useBack } from '../back'
import { useEffect, useRef, useState } from 'react'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { COLORS, colorName, type Color, type Highlight } from './api'

interface Props {
  highlight: Highlight
  onChange: (what: { color: Color; comment?: string }) => Promise<boolean>
  onCard: () => void
  onNote: () => void
  onRemove: () => void
  onClose: () => void
}

/** What can be done with a highlight. The comment is saved a moment after typing and when this closes. */
export default function HighlightSheet({ highlight, onChange, onCard, onNote, onRemove, onClose }: Props) {
  const [comment, setComment] = useState(highlight.comment)
  const saved = useRef(highlight.comment.trim())
  const save = useRef(() => {})
  useBack(onClose)
  save.current = () => {
    const text = comment.trim()
    if (text === saved.current) return
    const before = saved.current
    saved.current = text
    void onChange({ color: highlight.color, comment: text }).then((ok) => !ok && (saved.current = before))
  }
  useEffect(() => {
    const timer = setTimeout(() => save.current(), 1200)
    return () => clearTimeout(timer)
  }, [comment])
  useEffect(() => () => save.current(), [])

  return (
    <div className="pdf-sheet" role="group" aria-label={t('Diese Markierung')}>
      <div className="pdf-sheet-top">
        {COLORS.map((c) => (
          <button key={c} className={`pdf-color ${c}`} aria-pressed={highlight.color === c} aria-label={colorName(c)} title={colorName(c)} onClick={() => void onChange({ color: c })} />
        ))}
        <span className="grow" />
        <button className="icon-btn" aria-label={t('Markierung löschen')} title={t('Markierung löschen')} onClick={() => ((saved.current = comment.trim()), onRemove())}><Icon name="trash" /></button>
        <button className="icon-btn" aria-label={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
      </div>
      <textarea
        className="text-input" rows={2} value={comment} maxLength={10_000} autoFocus={!highlight.comment && !matchMedia('(pointer: coarse)').matches}
        placeholder={t('Kommentar (optional)')} aria-label={t('Kommentar')} onChange={(e) => setComment(e.target.value)}
      />
      <div className="pdf-sheet-actions">
        <button className="btn" onClick={() => (save.current(), onCard())}><Icon name="cards" /> {t('Karteikarte machen')}</button>
        <button className="btn" onClick={() => (save.current(), onNote())}><Icon name="note" /> {t('In Notiz einfügen')}</button>
      </div>
    </div>
  )
}
