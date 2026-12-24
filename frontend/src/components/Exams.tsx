import { useBack } from '../back'
import { usePhone } from '../useMedia'
import { useState } from 'react'
import { examApi, titleOf, type Exam, type ExamInput, type NoteSummary } from '../api'
import { Icon } from './Icons'
import MoreMenu from './MoreMenu'
import { daysUntil, inDays } from './daily'
import { locale, t } from '../i18n'

interface Props {
  exams: Exam[]
  notes: NoteSummary[]
  onChanged: () => void
  onStudy: (exam: number) => void
  onTest: (exam: number) => void
}

const DAY = 86_400_000
const isoDate = (ms: number) => {
  const d = new Date(ms)
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`
}

export default function Exams({ exams, notes, onChanged, onStudy, onTest }: Props) {
  const [editing, setEditing] = useState<Exam | 'new' | null>(null)
  const [failed, setFailed] = useState(false)

  const phone = usePhone()
  useBack(() => setEditing(null), !!editing)

  const next = exams.filter((e) => daysUntil(e.date) >= 0).sort((a, b) => a.date - b.date)[0]

  const save = async (input: ExamInput) => {
    try {
      if (editing === 'new') await examApi.create(input)
      else if (editing) await examApi.update(editing.id, input)
    } catch {
      return setFailed(true)
    }
    setFailed(false)
    setEditing(null)
    onChanged()
  }

  return (
    <div className="scroll">
      <div className="page exam-page">
        <h1 className="page-title">{phone && editing ? (editing === 'new' ? t('Prüfung anlegen') : t('Prüfung ändern')) : t('Prüfungen')}</h1>
        {!(phone && editing) && <p className="page-sub">{t('Synapse verteilt die Karten so, dass du rechtzeitig fertig bist.')}</p>}

        {editing ? (
          <ExamForm
            key={editing === 'new' ? 'new' : editing.id}
            exam={editing === 'new' ? null : editing}
            notes={notes}
            onSave={save}
            failed={failed}
            onCancel={() => (setFailed(false), setEditing(null))}
          />
        ) : (
          <button className={exams.length ? 'btn' : 'btn primary'} style={{ marginBottom: 18 }} onClick={() => setEditing('new')}>
            <Icon name="plus" /> {t('Prüfung anlegen')}
          </button>
        )}

        {!(phone && editing) && <div className="exam-list">
          {exams.map((e) => {
            const p = e.progress
            const days = daysUntil(e.date)
            const learned = p.cards - p.new - p.mastered
            return (
              <div className="exam" key={e.id}>
                <h2>{e.name}</h2>
                <div className={`when ${days < 0 ? 'past' : ''}`}>
                  {new Date(e.date).toLocaleDateString(locale, { weekday: 'short', day: 'numeric', month: 'long', year: 'numeric' })}
                  {' · '}
                  <b>{inDays(days)}</b>
                </div>
                <div className="exam-actions">
                  <button className={e === next ? 'btn primary' : 'btn'} onClick={() => onStudy(e.id)} disabled={!p.cards}>{t('Lernen')}</button>
                  <button className="btn" onClick={() => onTest(e.id)} title={t('Test auf Zeit über alle Notizen dieser Prüfung')}>{t('Probeprüfung')}</button>
                  <MoreMenu items={[
                    { icon: 'edit', label: t('Bearbeiten'), run: () => setEditing(e) },
                    {
                      icon: 'trash', label: t('Löschen'), danger: true, run: async () => {
                        if (!confirm(t('Prüfung „{name}“ löschen?', { name: e.name }))) return
                        await examApi.remove(e.id)
                        onChanged()
                      },
                    },
                  ]} />
                </div>
                <div className="bar" title={t('{mastered} sicher, {learned} angefangen, {new} neu', { mastered: p.mastered, learned, new: p.new })}>
                  <div className="m" style={{ width: `${(p.mastered / Math.max(1, p.cards)) * 100}%` }} />
                  <div className="l" style={{ width: `${(learned / Math.max(1, p.cards)) * 100}%` }} />
                </div>
                <div className="exam-stats">
                  <span><b>{p.mastered}</b>/ {p.cards} {t('sicher')}</span>
                  <span title={t('erwartete Erinnerung am Prüfungstag')}><b>{Math.round(p.predicted_retention * 100)}%</b> {t('am Prüfungstag')}</span>
                  {days >= 0 && p.due + p.new_today > 0 && <span><b>{p.due + p.new_today}</b> {t('heute dran')}</span>}
                </div>
                <div className="exam-notes">{e.notes.map((n) => titleOf(n.title)).join(' · ') || t('Keine Notizen ausgewählt')}</div>
              </div>
            )
          })}
        </div>}
      </div>
    </div>
  )
}

function ExamForm({ exam, notes, failed, onSave, onCancel }: {
  exam: Exam | null
  notes: NoteSummary[]
  failed: boolean
  onSave: (e: ExamInput) => void
  onCancel: () => void
}) {
  const [name, setName] = useState(exam?.name ?? '')
  const [date, setDate] = useState(exam ? isoDate(exam.date) : isoDate(Date.now() + 14 * DAY))
  const [picked, setPicked] = useState<Set<number>>(new Set(exam?.notes.map((n) => n.id) ?? []))
  const [filter, setFilter] = useState('')

  const toggle = (id: number) =>
    setPicked((p) => {
      const n = new Set(p)
      if (n.has(id)) n.delete(id)
      else n.add(id)
      return n
    })
  // what is chosen already comes first, so nobody has to look for it
  const [first] = useState(picked)
  const visible = notes
    .filter((n) => n.title.toLowerCase().includes(filter.toLowerCase()))
    .sort((a, b) => Number(first.has(b.id)) - Number(first.has(a.id)))

  return (
    <form
      className="form exam-form"
      onSubmit={(e) => {
        e.preventDefault()
        if (name.trim()) onSave({ name: name.trim(), date: exam && date === isoDate(exam.date) ? exam.date : date, note_ids: [...picked] })
      }}
    >
      <div className="form-row">
        <label className="field">
          {t('Name')}
          <input type="text" required value={name} autoFocus={!exam} placeholder={t('z. B. Biologie-Klausur')} onChange={(e) => setName(e.target.value)} />
        </label>
        <label className="field" style={{ flex: '0 0 180px' }}>
          {t('Datum')}
          <input type="date" required value={date} onChange={(e) => setDate(e.target.value)} />
        </label>
      </div>
      <div className="field">
        {t('Notizen ({n})', { n: picked.size })}
        {notes.length > 8 && <input type="search" aria-label={t('Filtern')} placeholder={t('Filtern')} value={filter} onChange={(e) => setFilter(e.target.value)} />}
        <div className="pick-list">
          {visible.map((n) => (
            <label key={n.id}>
              <input type="checkbox" checked={picked.has(n.id)} onChange={() => toggle(n.id)} />
              {titleOf(n.title)}
            </label>
          ))}
        </div>
      </div>
      {failed && <p className="error-text" role="alert">{t('Das hat nicht geklappt. Bitte versuche es noch einmal.')}</p>}
      <div className="form-actions">
        <button type="button" className="btn ghost" onClick={onCancel}>{t('Abbrechen')}</button>
        <button type="submit" className="btn primary">{t('Speichern')}</button>
      </div>
    </form>
  )
}
