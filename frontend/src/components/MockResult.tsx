import Hint from './Hint'
import { useBack } from '../back'
import { useState } from 'react'
import { titleOf, type NoteSummary } from '../api'
import { Icon } from './Icons'
import MathText from './MathText'
import { clean, maskOrder, maskStyle } from './cards'
import { isBlank, mockApi, percent, type Grade, type MockItem, type MockTest } from './mockApi'
import { locale, t } from '../i18n'

interface Props {
  test: MockTest
  notes: NoteSummary[]
  onClose: () => void
  onOpenNote: (id: number) => void
  onStudy: (path: string, name: string) => void
  onChanged: () => void
}

const GRADES: { g: Grade; label: string; cls: string }[] = [
  { g: 2, label: t('Richtig'), cls: 'right' },
  { g: 1, label: t('Teilweise'), cls: 'partly' },
  { g: 0, label: t('Falsch'), cls: 'wrong' },
]

/** After the test: own answer next to the right one, grades, and what to look at again. */
export default function MockResult({ test, notes, onClose, onOpenNote, onStudy, onChanged }: Props) {
  const [items, setItems] = useState(test.items)
  const [canSchedule, setCanSchedule] = useState(test.can_schedule)
  const [scheduled, setScheduled] = useState<string | null>(test.scheduled ? t('In den Lernplan übernommen.') : null)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  useBack(onClose)

  const grade = async (list: { position: number; grade: Grade }[]) => {
    const before = items
    const next = new Map(list.map((x) => [x.position, x.grade]))
    setItems((all) => all.map((i) => (next.has(i.position) ? { ...i, grade: next.get(i.position)!, automatic: false } : i)))
    try {
      setCanSchedule((await mockApi.grade(test.id, list)).can_schedule)
      setError(null)
    } catch {
      setItems((all) => all.map((i) => (next.has(i.position) ? before.find((b) => b.position === i.position)! : i)))
      setError(t('Bewertung nicht gespeichert – bitte noch einmal.'))
    }
  }

  const schedule = async () => {
    setBusy(true)
    try {
      const r = await mockApi.schedule(test.id)
      setScheduled(
        r.skipped
          ? t('In den Lernplan übernommen: {n} Karten. {skipped} übersprungen, weil sie seitdem geändert oder gelernt wurden.', { n: r.updated, skipped: r.skipped })
          : t('In den Lernplan übernommen.'),
      )
      setError(null)
      onChanged()
    } catch {
      setError(t('Das hat nicht geklappt. Bitte versuche es noch einmal.'))
    }
    setBusy(false)
  }

  const open = items.filter((i) => i.grade == null)
  const openBlank = open.filter((i) => isBlank(i.answer))
  const score = items.reduce((s, i) => s + (i.grade ?? 0), 0) / Math.max(1, 2 * items.length)
  const minutes = Math.max(1, Math.round(((test.finished_at ?? test.started_at) - test.started_at) / 60_000))

  const byNote = new Map<number, { id: number; title: string; exists: boolean; points: number; count: number }>()
  for (const i of items) {
    const n = byNote.get(i.note_id!) ?? { id: i.note_id!, title: titleOf(i.note_title ?? ''), exists: !!i.note_exists, points: 0, count: 0 }
    n.points += i.grade ?? 0
    n.count++
    byNote.set(n.id, n)
  }
  const topics = [...byNote.values()].sort((a, b) => a.points / a.count - b.points / b.count || b.count - a.count)

  return (
    <div className="scroll">
      <div className="page mock-page">
        <button className="mock-back" onClick={onClose}><Icon name="back" /> {t('Probeprüfung')}</button>
        <h1 className="page-title">{test.exam_name}</h1>
        <p className="page-sub">
          {new Date(test.started_at).toLocaleString(locale, { day: 'numeric', month: 'long', year: 'numeric', hour: '2-digit', minute: '2-digit' })}
          {' · '}
          {minutes === 1 ? t('1 Minute') : t('{n} Minuten', { n: minutes })}
        </p>

        {open.length > 0 ? (
          <div className="mock-box">
            <p>
              <b>{open.length === 1 ? t('Noch 1 Frage zu bewerten') : t('Noch {n} Fragen zu bewerten', { n: open.length })}</b><br />
              {t('Vergleiche deine Antwort mit der richtigen.')}
            </p>
            {openBlank.length > 0 && (
              <button className="btn" onClick={() => grade(openBlank.map((i) => ({ position: i.position, grade: 0 as Grade })))}>
                {t('Leere als falsch werten ({n})', { n: openBlank.length })}
              </button>
            )}
          </div>
        ) : (
          <>
            <div className="mock-score"><b>{percent(score)}</b> {t('{a} richtig, {b} teilweise, {c} falsch', { a: count(items, 2), b: count(items, 1), c: count(items, 0) })}</div>
            <h2 className="mock-h2">{t('Nach Notiz, Schwächstes zuerst')}</h2>
            <ul className="mock-topics">
              {topics.map((n) => {
                const path = n.exists ? notes.find((x) => x.id === n.id)?.path : undefined
                const p = n.points / (2 * n.count)
                return (
                  <li key={n.id}>
                    {n.exists ? <button className="mock-topic" onClick={() => onOpenNote(n.id)} title={t('Notiz öffnen')}>{n.title}</button> : <span className="mock-topic">{n.title}</span>}
                    <span className="mock-meter" aria-hidden><i className={p >= 0.8 ? 'right' : p >= 0.5 ? 'partly' : 'wrong'} style={{ width: `${p * 100}%` }} /></span>
                    <span className="mock-pct">{percent(p)}</span>
                    {path ? <button className="btn ghost small" onClick={() => onStudy(path, n.title)}>{t('Lernen')}</button> : <span />}
                  </li>
                )
              })}
            </ul>
            {scheduled ? (
              <p className="muted">✓ {scheduled}</p>
            ) : (
              canSchedule && (
                <div className="mock-box">
                  <div>
                    <b>{t('Ergebnis für den Lernplan nutzen?')}</b>
                    <Hint short={t('Falsches kommt dann bald wieder dran.')} full={t('Falsches kommt dann bald wieder dran, Gewusstes später. Das geht einmal pro Test, danach zählt eine geänderte Bewertung nur noch für das Ergebnis.')} />
                  </div>
                  <button className="btn primary" disabled={busy} onClick={schedule}>{t('Übernehmen')}</button>
                </div>
              )
            )}
          </>
        )}
        {error && <p className="error-text" role="alert">{error}</p>}

        <h2 className="mock-h2">{t('Alle Fragen')}</h2>
        <ol className="mock-items">
          {items.map((i, n) => (
            <li key={i.position} className="mock-item">
              <div className="mock-item-q">
                <span className="mock-num">{n + 1}</span>
                <div><MathText text={clean(i.front)} /></div>
              </div>
              {i.kind === 'occlusion' ? (
                <Occlusion item={i} />
              ) : (
                <div className="mock-compare">
                  <div>
                    <h3>{t('Deine Antwort')}</h3>
                    {isBlank(i.answer) ? <p className="muted">{t('leer')}</p> : <p>{typeof i.answer === 'string' ? i.answer : i.answer.map((x) => x.trim() || '–').join(' · ')}</p>}
                  </div>
                  <div>
                    <h3>{t('Richtig')}</h3>
                    <Solution item={i} />
                  </div>
                </div>
              )}
              <div className="mock-grade" role="group" aria-label={t('Frage {n} bewerten', { n: n + 1 })}>
                {GRADES.map(({ g, label, cls }) => (
                  <button key={g} className={`${cls} ${i.grade === g ? 'on' : ''}`} aria-pressed={i.grade === g} onClick={() => i.grade !== g && grade([{ position: i.position, grade: g }])}>
                    {label}
                  </button>
                ))}
                {i.automatic && <span className="muted small">{t('automatisch')}</span>}
                {i.note_exists && <button className="mock-source" onClick={() => onOpenNote(i.note_id!)} title={t('Notiz öffnen')}>{titleOf(i.note_title ?? '')}</button>}
              </div>
            </li>
          ))}
        </ol>
      </div>
    </div>
  )
}

const count = (items: MockItem[], g: Grade) => items.filter((i) => i.grade === g).length

function Solution({ item }: { item: MockItem }) {
  if (item.kind === 'list') return <ul>{(item.data.items ?? []).map((x, i) => <li key={i}><MathText text={clean(x)} /></li>)}</ul>
  if (item.kind === 'cloze')
    return (
      <p>
        {(item.data.segments ?? []).map((s, i) => (s.cloze !== undefined ? <mark key={i}><MathText text={clean(s.cloze)} /></mark> : <span key={i}><MathText text={clean(s.text ?? '')} /></span>))}
      </p>
    )
  return <p><MathText text={clean(item.data.back ?? '')} /></p>
}

function Occlusion({ item }: { item: MockItem }) {
  const masks = maskOrder((item.data.masks ?? []).map((m, at) => ({ ...m, at })))
  const answer = Array.isArray(item.answer) ? item.answer : []
  return (
    <>
      <div className="fc-image mock-image">
        <img src={item.data.src} alt={item.front} />
        {masks.map((m) => <div key={m.at} className="fc-mask open" style={maskStyle(m)} />)}
      </div>
      <ol className="mock-areas">
        {masks.map((m) => (
          <li key={m.at}>{answer[m.at]?.trim() || <span className="muted">{t('leer')}</span>}{m.label && <> → <b>{m.label}</b></>}</li>
        ))}
      </ol>
    </>
  )
}
