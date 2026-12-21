import { useCallback, useEffect, useState } from 'react'
import type { Exam, NoteSummary } from '../api'
import { Icon } from './Icons'
import MockResult from './MockResult'
import MockRun from './MockRun'
import { mockApi, percent, type MockSummary, type MockTest } from './mockApi'
import { locale, t } from '../i18n'

interface Props {
  examId: number
  exam?: Exam
  notes: NoteSummary[]
  onBack: () => void
  onOpenNote: (id: number) => void
  onStudy: (path: string, name: string) => void
  onChanged: () => void
}

const questionCount = (n: number) => (n === 1 ? t('1 Frage') : t('{n} Fragen', { n }))

/** Timed test over the notes of one exam: start page with past tests → test → result. */
export default function MockExam({ examId, exam, notes, onBack, onOpenNote, onStudy, onChanged }: Props) {
  const [list, setList] = useState<{ available: number; tests: MockSummary[] } | null>(null)
  const [test, setTest] = useState<MockTest | null>(null)
  const [error, setError] = useState<string | null>(null)

  const load = useCallback(async () => {
    try {
      const l = await mockApi.list(examId)
      const running = l.tests.find((x) => !x.finished_at)
      if (running) setTest(await mockApi.get(running.id)) // its clock keeps going: straight back into it
      setList(l)
      setError(null)
    } catch {
      setError(t('Die Probeprüfungen konnten nicht geladen werden.'))
    }
  }, [examId])
  useEffect(() => {
    load()
  }, [load])

  const run = async (job: () => Promise<unknown>) => {
    setError(null)
    try {
      await job()
    } catch {
      setError(t('Das hat nicht geklappt. Bitte versuche es noch einmal.'))
    }
  }
  const close = () => {
    setTest(null)
    load()
  }

  if (test && !test.finished_at)
    return <MockRun key={test.id} test={test} onDone={setTest} onCancel={() => run(() => mockApi.remove(test.id).then(close))} />
  if (test)
    return <MockResult key={test.id} test={test} notes={notes} onClose={close} onOpenNote={onOpenNote} onStudy={onStudy} onChanged={onChanged} />

  return (
    <div className="scroll">
      <div className="page mock-page">
        <button className="mock-back" onClick={onBack}><Icon name="back" /> {t('Prüfungen')}</button>
        <h1 className="page-title">{t('Probeprüfung')}</h1>
        <p className="page-sub">
          {exam && <><b>{exam.name}</b>{' · '}</>}
          {t('Fragen aus allen Notizen dieser Prüfung, Unsicheres kommt häufiger dran. Die Lösungen siehst du erst am Ende.')}
        </p>
        {error && (
          <p className="error-text">
            {error} {!list && <button className="link-btn" onClick={load}>{t('Erneut versuchen')}</button>}
          </p>
        )}
        {list && list.available === 0 && (
          <p className="muted">{t('Die Notizen dieser Prüfung haben noch keine Karten. Schreibe zum Beispiel „Frage >> Antwort“ in eine Notiz, dann kannst du dich testen.')}</p>
        )}
        {list && list.available > 0 && (
          <StartForm available={list.available} onStart={(q, m) => run(async () => setTest(await mockApi.start(examId, q, m)))} />
        )}
        {list && list.tests.length > 0 && (
          <>
            <h2 className="mock-h2">{t('Bisherige Tests')}</h2>
            <ul className="mock-history">
              {list.tests.map((x) => (
                <li key={x.id}>
                  <button onClick={() => run(async () => setTest(await mockApi.get(x.id)))}>
                    <span>{new Date(x.started_at).toLocaleDateString(locale, { day: 'numeric', month: 'long', year: 'numeric' })}</span>
                    <span className="muted">{questionCount(x.questions)}</span>
                    <b>{x.score === null ? t('noch bewerten') : percent(x.score)}</b>
                  </button>
                  <button
                    className="icon-btn"
                    title={t('Löschen')}
                    aria-label={t('Löschen')}
                    onClick={() => confirm(t('Dieses Testergebnis löschen?')) && run(() => mockApi.remove(x.id).then(load))}
                  >
                    <Icon name="trash" />
                  </button>
                </li>
              ))}
            </ul>
          </>
        )}
      </div>
    </div>
  )
}

function StartForm({ available, onStart }: { available: number; onStart: (questions: number, minutes: number) => Promise<void> }) {
  const [questions, setQuestions] = useState(String(Math.min(20, available)))
  const [minutes, setMinutes] = useState<string | null>(null) // null = follows the number of questions
  const [busy, setBusy] = useState(false)
  const count = Math.min(available, Math.max(1, Math.round(Number(questions)) || 1))
  const time = minutes === null ? count : Math.min(600, Math.max(0, Math.round(Number(minutes)) || 0))
  return (
    <form
      className="form"
      onSubmit={async (e) => {
        e.preventDefault()
        setBusy(true)
        await onStart(count, time)
        setBusy(false)
      }}
    >
      <div className="form-row">
        <label className="field">
          {t('Fragen (höchstens {n})', { n: available })}
          <input className="text-input" type="number" inputMode="numeric" min={1} max={available} value={questions} onChange={(e) => setQuestions(e.target.value)} />
        </label>
        <label className="field">
          {t('Minuten (0 = ohne Zeitlimit)')}
          <input className="text-input" type="number" inputMode="numeric" min={0} max={600} value={minutes ?? String(count)} onChange={(e) => setMinutes(e.target.value)} />
        </label>
      </div>
      <div className="form-actions">
        <button className="btn primary" type="submit" disabled={busy}>
          {t('Test starten')}
        </button>
      </div>
    </form>
  )
}
