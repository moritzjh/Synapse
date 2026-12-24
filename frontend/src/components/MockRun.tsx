import { usePhone } from '../useMedia'
import MoreMenu from './MoreMenu'
import { useCallback, useEffect, useRef, useState } from 'react'
import { Icon } from './Icons'
import MathText from './MathText'
import { clean, maskOrder, maskStyle } from './cards'
import { isBlank, mockApi, type Answer, type MockItem, type MockTest } from './mockApi'
import { t } from '../i18n'

interface Props {
  test: MockTest
  onDone: (result: MockTest) => void
  onCancel: () => void
}

const clock = (ms: number) => {
  const s = Math.max(0, Math.ceil(ms / 1000))
  const mm = String(Math.floor(s / 60) % 60).padStart(2, '0')
  return `${s >= 3600 ? `${Math.floor(s / 3600)}:` : ''}${mm}:${String(s % 60).padStart(2, '0')}`
}

/** The test itself. Answers live on the server, so a reload or another device carries on where it was. */
export default function MockRun({ test, onDone, onCancel }: Props) {
  const [answers, setAnswers] = useState<Record<number, Answer>>(() => Object.fromEntries(test.items.map((i) => [i.position, i.answer])))
  const [index, setIndex] = useState(() => Math.max(0, test.items.findIndex((i) => isBlank(i.answer))))
  const [end] = useState(() => (test.remaining_ms === null ? null : Date.now() + test.remaining_ms))
  const [left, setLeft] = useState(test.remaining_ms)
  const [error, setError] = useState<string | null>(null)
  const [finishing, setFinishing] = useState(false)
  const unsaved = useRef(new Map<number, Answer>())
  const timer = useRef<ReturnType<typeof setTimeout>>(undefined)
  const over = useRef(false)
  const sending = useRef(Promise.resolve())

  // one after the other: an older answer must not arrive last, nor any after the test was handed in
  const save = useCallback(() => {
    const send = async () => {
      clearTimeout(timer.current)
      const batch = [...unsaved.current]
      unsaved.current.clear()
      const results = await Promise.allSettled(batch.map(([position, answer]) => mockApi.answer(test.id, position, answer)))
      const failed = batch.filter((_, i) => results[i].status === 'rejected')
      // finished meanwhile, for example on another device: nothing can be saved any more
      if (failed.length && !over.current) {
        const now = await mockApi.get(test.id).catch(() => null)
        if (now?.finished_at) {
          over.current = true
          return onDone(now)
        }
        for (const [position, answer] of failed) if (!unsaved.current.has(position)) unsaved.current.set(position, answer)
        timer.current = setTimeout(() => void save(), 3000)
      }
      setError(failed.length ? t('Nicht gespeichert – neuer Versuch…') : null)
    }
    return (sending.current = sending.current.then(send, send))
  }, [test.id, onDone])

  const finish = useCallback(async () => {
    if (over.current) return
    setFinishing(true)
    try {
      await save()
      if (over.current) return
      // handed in now, an answer that has not arrived would count as empty
      if (unsaved.current.size && (end === null || Date.now() < end)) throw new Error('unsaved')
      const result = await mockApi.finish(test.id)
      over.current = true
      onDone(result)
    } catch {
      setFinishing(false)
      setError(t('Der Test konnte nicht beendet werden. Bitte versuche es noch einmal.'))
    }
  }, [save, test.id, onDone, end])

  useEffect(() => {
    if (end === null) return
    let done = false
    const tick = () => {
      const ms = end - Date.now()
      setLeft(ms)
      if (ms <= 0 && !done) {
        done = true
        void finish()
      }
    }
    const i = setInterval(tick, 500)
    return () => clearInterval(i)
  }, [end, finish])

  // leaving the page or closing the tab: send what was typed last
  useEffect(() => {
    const send = () => {
      for (const [position, answer] of unsaved.current) mockApi.answer(test.id, position, answer).catch(() => {})
      unsaved.current.clear()
      clearTimeout(timer.current)
    }
    window.addEventListener('pagehide', send)
    return () => {
      window.removeEventListener('pagehide', send)
      send()
    }
  }, [test.id])

  const change = (position: number, answer: Answer) => {
    setAnswers((a) => ({ ...a, [position]: answer }))
    unsaved.current.set(position, answer)
    clearTimeout(timer.current)
    timer.current = setTimeout(() => void save(), 600)
  }

  const phone = usePhone()
  const [all, setAll] = useState(false) // the numbers of all questions, on a phone only when asked for
  const item = test.items[index]
  const last = index === test.items.length - 1
  const blank = test.items.filter((i) => isBlank(answers[i.position])).length
  const giveUp = () => confirm(t('Test abbrechen? Deine Antworten werden verworfen.')) && onCancel()
  const askFinish = () => {
    if (blank && !confirm(blank === 1 ? t('1 Frage ist noch leer. Trotzdem abgeben?') : t('{n} Fragen sind noch leer. Trotzdem abgeben?', { n: blank }))) return
    void finish()
  }

  return (
    <div className="scroll">
      <div className="mock-top">
        {phone ? (
          <button className={`mock-name mock-where ${all ? 'on' : ''}`} aria-expanded={all} onClick={() => setAll(!all)}>
            {t('Frage {n} von {total}', { n: index + 1, total: test.items.length })} <Icon name="chevron" />
          </button>
        ) : <b className="mock-name">{test.exam_name}</b>}
        {left !== null && (
          <span className={`mock-clock ${left < 60_000 ? 'low' : ''}`} role="timer" aria-label={t('Verbleibende Zeit')}>{clock(left)}</span>
        )}
        {phone ? (
          <MoreMenu items={[
            { icon: 'check', label: t('Abgeben'), run: askFinish },
            { icon: 'x', label: t('Test abbrechen'), danger: true, run: giveUp },
          ]} />
        ) : (
          <>
            <button className="btn ghost" onClick={giveUp}>{t('Abbrechen')}</button>
            <button className="btn" onClick={askFinish} disabled={finishing}>{t('Abgeben')}</button>
          </>
        )}
      </div>
      <div className="page mock-run">
        {(!phone || all) && <nav className="mock-dots" aria-label={t('Alle Fragen')}>
          {test.items.map((i, n) => (
            <button
              key={i.position}
              className={`${n === index ? 'on' : ''} ${isBlank(answers[i.position]) ? '' : 'answered'}`}
              aria-current={n === index ? 'step' : undefined}
              aria-label={isBlank(answers[i.position]) ? t('Frage {n}, leer', { n: n + 1 }) : t('Frage {n}, beantwortet', { n: n + 1 })}
              onClick={() => (setIndex(n), setAll(false))}
            >
              {n + 1}
            </button>
          ))}
        </nav>}
        <form
          key={item.position}
          className="mock-question"
          onSubmit={(e) => {
            e.preventDefault()
            if (!last) setIndex(index + 1)
          }}
        >
          {!phone && <p className="mock-count">{t('Frage {n} von {total}', { n: index + 1, total: test.items.length })}</p>}
          <Question item={item} answer={answers[item.position]} onChange={(a) => change(item.position, a)} />
          {error && <p className="error-text" role="alert">{error}</p>}
          <div className="mock-nav">
            <button type="button" className="btn" disabled={index === 0} onClick={() => setIndex(index - 1)}><Icon name="back" /> {t('Zurück')}</button>
            {last ? (
              <button type="button" className="btn primary" onClick={askFinish} disabled={finishing}>{t('Abgeben')}</button>
            ) : (
              <button type="submit" className="btn primary" title={t('Strg+Enter')}>{t('Weiter')}</button>
            )}
          </div>
        </form>
      </div>
    </div>
  )
}

function Question({ item, answer, onChange }: { item: MockItem; answer: Answer; onChange: (a: Answer) => void }) {
  const parts = Array.isArray(answer) ? answer : []
  const setPart = (i: number, count: number, value: string) => onChange(Array.from({ length: count }, (_, k) => (k === i ? value : (parts[k] ?? ''))))

  if (item.kind === 'cloze') {
    const segments = item.data.segments ?? []
    const count = segments.filter((s) => s.gap).length
    let gap = -1
    return (
      <div className="mock-q mock-cloze">
        {segments.map((s, i) => {
          if (!s.gap) return <span key={i}><MathText text={clean(s.text ?? '')} /></span>
          const g = ++gap
          return (
            <input
              key={i}
              className="mock-gap"
              autoFocus={g === 0}
              maxLength={500}
              autoComplete="off"
              autoCapitalize="off"
              aria-label={t('Lücke {n}', { n: g + 1 })}
              value={parts[g] ?? ''}
              size={Math.max(10, (parts[g] ?? '').length + 1)}
              onChange={(e) => setPart(g, count, e.target.value)}
            />
          )
        })}
      </div>
    )
  }

  if (item.kind === 'occlusion') {
    // numbered in reading order; the answer keeps the order of the card
    const masks = maskOrder((item.data.masks ?? []).map((m, at) => ({ ...m, at })))
    return (
      <>
        <div className="fc-image mock-image">
          <img src={item.data.src} alt={item.front} />
          {masks.map((m, i) => <div key={m.at} className="fc-mask" style={maskStyle(m)}>{i + 1}</div>)}
        </div>
        <div className="mock-labels">
          {masks.map((m, i) => (
            <label key={m.at}>
              <b>{i + 1}</b>
              <input className="text-input" autoFocus={i === 0} maxLength={500} autoComplete="off" aria-label={t('Bereich {n}', { n: i + 1 })} value={parts[m.at] ?? ''} onChange={(e) => setPart(m.at, masks.length, e.target.value)} />
            </label>
          ))}
        </div>
      </>
    )
  }

  return (
    <>
      <div className="mock-q"><MathText text={clean(item.front)} /></div>
      {item.kind === 'list' && (
        <p className="muted">{item.data.count === 1 ? t('1 Punkt gesucht') : t('{n} Punkte gesucht, einer pro Zeile', { n: item.data.count ?? 0 })}</p>
      )}
      <textarea
        className="mock-text"
        autoFocus
        maxLength={5000}
        aria-label={t('Deine Antwort')}
        placeholder={t('Deine Antwort')}
        value={typeof answer === 'string' ? answer : ''}
        onChange={(e) => onChange(e.target.value)}
        onKeyDown={(e) => {
          if (e.key === 'Enter' && (e.ctrlKey || e.metaKey)) {
            e.preventDefault()
            e.currentTarget.form?.requestSubmit()
          }
        }}
      />
    </>
  )
}
