import { useRef } from 'react'
import type { NoteSummary } from '../api'
import { isDay, isoDay } from './daily'
import { Icon } from './Icons'
import { locale, t } from '../i18n'

interface Props {
  note: NoteSummary
  notes: NoteSummary[]
  onOpenNote: (id: number) => void
  onOpenDay: (date: string) => void
}

/** Above a daily note: the day in words, arrows to its neighbours, a calendar for any other day. */
export default function DayNav({ note, notes, onOpenNote, onOpenDay }: Props) {
  const picker = useRef<HTMLInputElement>(null)
  // the arrows only visit days that have a note, so browsing leaves no empty notes behind
  const days = notes.filter((n) => isDay(n.title)).sort((a, b) => (a.title < b.title ? -1 : 1))
  const before = days.filter((n) => n.title < note.title).pop()
  const after = days.find((n) => n.title > note.title)
  const [y, m, d] = note.title.split('-').map(Number)
  const words = new Date(y, m - 1, d).toLocaleDateString(locale, { weekday: 'long', day: 'numeric', month: 'long', year: 'numeric' })
  return (
    <nav className="day-nav" aria-label={t('Tag wechseln')}>
      <button className="icon-btn" disabled={!before} title={t('Vorherige Tagesnotiz')} aria-label={t('Vorherige Tagesnotiz')} onClick={() => before && onOpenNote(before.id)}>
        <Icon name="back" />
      </button>
      <span className="day-name">
        <button
          title={t('Anderen Tag öffnen')}
          onClick={() => {
            try {
              picker.current?.showPicker()
            } catch {
              picker.current?.focus() // older web views: type the date
            }
          }}
        >
          {words}
        </button>
        <input
          ref={picker}
          type="date"
          tabIndex={-1}
          aria-label={t('Anderen Tag öffnen')}
          defaultValue={note.title}
          onChange={(e) => e.target.value >= '1900' && e.target.value !== note.title && onOpenDay(e.target.value)}
        />
      </span>
      <button className="icon-btn day-next" disabled={!after} title={t('Nächste Tagesnotiz')} aria-label={t('Nächste Tagesnotiz')} onClick={() => after && onOpenNote(after.id)}>
        <Icon name="back" />
      </button>
      {note.title !== isoDay() && <button className="btn small" onClick={() => onOpenDay(isoDay())}>{t('Heute')}</button>}
    </nav>
  )
}
