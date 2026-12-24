import AiProblem from '../ai/Problem'
import { useCallback, useEffect, useRef, useState } from 'react'
import { api, cardApi, statusOf, titleOf, type Card, type Exam, type ReviewStats } from '../api'
import { openPdf, pdfTarget } from '../ask/PdfViewer'
import { chat, useAi } from '../ai/client'
import Markdown from '../ai/Markdown'
import { explainCard } from '../ai/prompts'
import { Icon } from './Icons'
import MathText from './MathText'
import { clean, maskOrder, maskStyle } from './cards'
import { locale, t } from '../i18n'
import { flush } from '../offline/outbox'
import { localQueue, ready, unsentRefs } from '../offline/pack'
import { current as connection, useOffline } from '../offline/state'
import { CardImage } from '../offline/ui'
import { keepRound, lastRound } from '../resume'
import { useTouch } from '../useMedia'
import { heldCard, hold, settle, takeBack } from './held'
import { useSwipe } from './useSwipe'

type Rating = 1 | 2 | 3 | 4

const RATINGS: { r: Rating; label: string; cls: string }[] = [
  { r: 1, label: t('Nochmal'), cls: 'again' },
  { r: 2, label: t('Schwer'), cls: 'hard' },
  { r: 3, label: t('Gut'), cls: 'good' },
  { r: 4, label: t('Einfach'), cls: 'easy' },
]

const KIND: Record<Card['kind'], { name: string; icon: 'text' | 'reset' | 'multi' | 'title' | 'image' }> = {
  basic: { name: t('Frage'), icon: 'text' },
  reverse: { name: t('Umgekehrt'), icon: 'reset' },
  list: { name: t('Liste'), icon: 'multi' },
  cloze: { name: t('Lückentext'), icon: 'title' },
  occlusion: { name: t('Bild'), icon: 'image' },
}

/** At most this long, for requests that have an answer on this device, too. */
const within = <T,>(ms: number, p: Promise<T>) => Promise.race([p, new Promise<never>((_, fail) => setTimeout(() => fail(new Error('slow')), ms))])

/** The cards to learn now: from Synapse, or the ones kept on this device. */
async function fetchQueue(exam?: number, path?: string, ahead = false): Promise<[Card[], ReviewStats]> {
  const ask = () => Promise.all([cardApi.queue(exam, path, ahead), cardApi.stats(exam, path)])
  if (!ready()) return ask()
  try {
    if (connection().offline) throw new Error('offline')
    await within(4000, flush()).catch(() => {})
    const [cards, stats] = await within(8000, ask())
    const unsent = await unsentRefs()
    return [cards.filter((c) => !c.ref || !unsent.has(c.ref)), stats]
  } catch (e) {
    const local = await localQueue(path)
    if (!local) throw e
    return [local.queue, local.stats]
  }
}

/** Records a rating. On a device with copies it can still be taken back: then the answer is true. */
async function giveRating(card: Card, rating: Rating, last: boolean): Promise<boolean> {
  await settle()
  if (!card.ref || !ready()) {
    await cardApi.review(card.id, rating, card.ref)
    return false
  }
  await hold(card, rating)
  // What comes after the last card is only known when it is recorded.
  if (last) await settle()
  return !last
}

const long = (s: string) => (s.length > 160 || s.split('\n').length > 4 ? ' long' : '')

function formatInterval(ms: number) {
  const min = ms / 60_000
  if (min < 60) return t('{n} Min', { n: Math.max(1, Math.round(min)) })
  const h = min / 60
  if (h < 24) return t('{n} Std', { n: Math.round(h) })
  const d = h / 24
  if (d < 30) return Math.round(d) === 1 ? t('1 Tag') : t('{n} Tage', { n: Math.round(d) })
  if (d < 365) return t('{n} Mon', { n: Math.round(d / 30) })
  return t('{n} J', { n: (d / 365).toLocaleString(locale, { minimumFractionDigits: 1, maximumFractionDigits: 1 }) })
}

/** Parts of the answer that must be revealed before rating. */
function partCount(card: Card) {
  if (card.kind === 'list') return card.data.items?.length ?? 0
  if (card.kind === 'cloze') return card.data.segments?.filter((s) => 'cloze' in s).length ?? 0
  if (card.kind === 'occlusion') return card.data.masks?.length ?? 0
  return 1
}

/** A folder ("Uni/Bio") or note file ("Uni/Bio/Zelle.md") to study on its own. */
export interface StudyScope {
  path: string
  name: string
}

interface Props {
  exam?: number
  scope?: StudyScope
  exams: Exam[]
  onExam: (exam?: number) => void
  onOpenNote: (id: number) => void
  onChanged: () => void
  onConfuse: () => void
  onCreateNote: () => void
  onDone: () => void
}

/** Two quick taps on "show answer" must not rate the card, too: the buttons appear at the same place. */
const DOUBLE_TAP = 350

export default function Review({ exam, scope, exams, onExam, onOpenNote, onChanged, onConfuse, onCreateNote, onDone }: Props) {
  const path = scope?.path
  const [queue, setQueue] = useState<Card[] | null>(null)
  const [stats, setStats] = useState<ReviewStats | null>(null)
  const [revealed, setRevealed] = useState<Set<number>>(new Set())
  const [ratings, setRatings] = useState<Rating[]>([])
  const [leaving, setLeaving] = useState<Rating | null>(null)
  const cardRef = useRef<HTMLElement>(null)
  const shownAt = useRef(0)
  const [undo, setUndo] = useState(false)
  const touch = useTouch()
  const round = `${exam ?? 0}:${path ?? ''}`

  const [failed, setFailed] = useState(false)
  const { offline } = useOffline()

  const early = useRef(false) // this round also has the cards that come back in a few minutes
  const load = useCallback(async (ahead = false) => {
    early.current = ahead
    try {
      await settle()
      const [all, s] = await fetchQueue(exam, path, ahead)
      const q = all.filter((c) => c.id !== heldCard()?.id)
      const last = lastRound(round)
      const at = q.findIndex((c) => c.id === last?.card)
      if (at > 0) q.unshift(...q.splice(at, 1))
      setQueue(q)
      setStats(s)
      if (last && q.length) setRatings(last.ratings)
      setRevealed(new Set(at >= 0 ? last!.revealed : []))
      setFailed(false)
    } catch {
      setFailed(true)
    }
  }, [exam, path, round])

  useEffect(() => {
    load()
  }, [load])

  // What is still held is sent when this page is left.
  useEffect(() => () => void settle().then(onChanged), [onChanged])
  // Sent because the app went to the background: too late to take it back.
  useEffect(() => {
    const back = () => !document.hidden && void settle().finally(() => setUndo(!!heldCard()))
    document.addEventListener('visibilitychange', back)
    return () => document.removeEventListener('visibilitychange', back)
  }, [])

  // Space reveals – make sure it doesn't also "click" a focused sidebar button.
  useEffect(() => {
    ;(document.activeElement as HTMLElement | null)?.blur?.()
  }, [])

  const card = queue?.[0]
  const parts = card ? partCount(card) : 0

  // Long cards scroll inside: keep the part that was just revealed (and the next one) in view.
  useEffect(() => {
    const el = cardRef.current?.querySelector('.fc-list li.next, .gap.next, .fc-list li.open:last-child')
    el?.scrollIntoView({ block: 'nearest', behavior: 'smooth' })
  }, [revealed])
  const allRevealed = card ? revealed.size >= parts : false
  const done = ratings.length

  useEffect(() => {
    if (queue) keepRound(card ? { of: round, ratings, card: card.id, revealed: [...revealed] } : undefined)
  }, [queue, card, round, ratings, revealed])
  useEffect(() => {
    if (allRevealed) shownAt.current = performance.now()
  }, [allRevealed, card])

  /** Back to the card before, with its answer: only the rating was wrong. */
  const putBack = useCallback((before: Card) => {
    setQueue((q) => [before, ...(q ?? [])])
    setRatings((x) => x.slice(0, -1))
    setRevealed(new Set(Array.from({ length: partCount(before) }, (_, i) => i)))
    setUndo(false)
  }, [])
  const takeLast = useCallback(() => {
    const before = leaving ? undefined : takeBack()
    if (!before) return
    putBack(before)
    setStats((s) => s && (before.state === 0 ? { ...s, new: s.new + 1 } : { ...s, due: s.due + 1 }))
  }, [leaving, putBack])

  const revealNext = useCallback(() => {
    for (let i = 0; i < parts; i++) if (!revealed.has(i)) return setRevealed(new Set(revealed).add(i))
  }, [parts, revealed])
  const reveal = (i: number) => setRevealed((r) => new Set(r).add(i))

  const rate = useCallback(
    async (r: Rating) => {
      if (!card || leaving) return
      setLeaving(r)
      const last = queue!.length === 1
      let back: boolean
      try {
        back = (await Promise.all([giveRating(card, r, last), new Promise((ok) => setTimeout(ok, 260))]))[0]
      } catch (e) {
        // the card was deleted or changed meanwhile: on with what there is now
        if (statusOf(e) === 404) {
          await load()
          return setLeaving(null)
        }
        // not recorded: keep the card so it can be graded again
        setLeaving(null)
        setFailed(true)
        setUndo(false)
        return
      }
      setFailed(false)
      setRatings((x) => [...x, r])
      if (last) {
        keepRound({ of: round, ratings: [...ratings, r], revealed: [] })
        // The card stays away until it is known what comes next: shown again, it could be graded twice.
        await load()
      } else {
        const rest = queue!.slice(1)
        if (back) setStats((s) => s && (card.state === 0 ? { ...s, new: Math.max(0, s.new - 1) } : { ...s, due: Math.max(0, s.due - 1) }))
        else cardApi.stats(exam, path).then(setStats).catch(() => {})
        setQueue((q) => (q === queue ? rest : q))
        setRevealed(new Set())
      }
      setUndo(back)
      setLeaving(null)
      onChanged()
    },
    [card, queue, load, onChanged, leaving, ratings, round, exam, path],
  )
  const tapRate = (r: Rating) => (!touch || performance.now() - shownAt.current > DOUBLE_TAP) && void rate(r)
  useSwipe(cardRef, touch && allRevealed && !leaving, (right) => void rate(right ? 3 : 1))

  // Back in this window: cards may have been learned, changed or deleted in another one, or a new day has begun.
  const untouched = !revealed.size && !leaving
  useEffect(() => {
    if (!untouched) return
    let stale = false
    const look = () => {
      if (document.visibilityState !== 'visible') return
      fetchQueue(exam, path, early.current).then(([q, s]) => {
        if (stale) return
        setQueue((old) => {
          const at = q.findIndex((c) => c.id === old?.[0]?.id) // the card that is being read stays
          return at > 0 ? [q[at], ...q.slice(0, at), ...q.slice(at + 1)] : q
        })
        setStats(s)
      }).catch(() => {})
    }
    window.addEventListener('focus', look)
    document.addEventListener('visibilitychange', look)
    return () => {
      stale = true
      window.removeEventListener('focus', look)
      document.removeEventListener('visibilitychange', look)
    }
  }, [untouched, exam, path])

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const target = e.target as HTMLElement
      if ((e.ctrlKey || e.metaKey) && !e.shiftKey && e.key === 'z' && !target.closest('input, textarea, .modal')) {
        e.preventDefault()
        return takeLast()
      }
      // Only plain key presses on the page itself: a focused button, link or dialog keeps its own Enter/Space.
      if (!card || e.repeat || e.ctrlKey || e.metaKey || e.altKey) return
      if (target.closest('input, select, textarea, button, a, [role="dialog"], .modal') || document.querySelector('.modal-backdrop')) return
      if (e.key === ' ' || e.key === 'Enter') {
        e.preventDefault()
        if (!allRevealed) revealNext()
        else if (e.key === 'Enter') rate(3)
      } else if (allRevealed && ['1', '2', '3', '4'].includes(e.key)) {
        rate(Number(e.key) as Rating)
      }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [card, allRevealed, revealNext, rate, takeLast])

  if (!queue || !stats)
    return (
      <div className="scroll">
        {failed && (
          <div className="empty-state">
            <p>{t('Die Karten konnten nicht geladen werden.')}</p>
            <button className="btn" onClick={() => load()}>{t('Erneut versuchen')}</button>
          </div>
        )}
      </div>
    )
  const current = exams.find((e) => e.id === exam)
  const total = done + queue.length
  const noCards = !scope && !exam && stats.total === 0

  return (
    <div className={`scroll study ${done && card ? 'going' : ''} ${!scope && (offline || !exams.length) ? 'one-deck' : ''}`}>
      {!noCards && <div className="study-top">
        <label className="study-deck">
          <Icon name="cards" />
          <select aria-label={t('Welche Karten')} value={scope ? -1 : exam ?? 0} onChange={(e) => onExam(Number(e.target.value) || undefined)}>
            {scope && <option value={-1}>{scope.name}</option>}
            <option value={0}>{t('Alle Karten')}</option>
            {!offline && exams.map((e) => <option key={e.id} value={e.id}>{e.name}</option>)}
          </select>
        </label>
        <div className="study-progress">
          <div className="study-bar"><div style={{ width: `${(done / Math.max(1, total)) * 100}%` }} /></div>
          <span>{card ? `${done + 1} / ${total}` : `${done} / ${done}`}</span>
        </div>
        <button className="study-mode" hidden={offline} onClick={onConfuse} title={t('Ähnliche Karten nebeneinander: trainiert, sie nicht zu verwechseln')}>
          {t('Verwechslungen')}
        </button>
        <div className="study-counts">
          <span title={t('neue Karten heute')}><i className="dot-new" />{stats.new}</span>
          <span title={t('fällige Wiederholungen')}><i className="dot-due" />{stats.due}</span>
        </div>
      </div>}

      {!card ? (
        <Summary ratings={ratings} noCards={noCards} onCreateNote={onCreateNote} examName={scope?.name ?? current?.name} onAgain={() => load(true)} onConfuse={offline || !stats.total ? undefined : onConfuse} onDone={touch ? onDone : undefined} />
      ) : (
        <div className="stage">
          <div className={`deck ${queue.length > 1 ? 'stacked' : ''}`}>
            <article
              ref={cardRef}
              key={card.id}
              data-right={t('Gut')}
              data-left={t('Nochmal')}
              // the whole card is the button, wherever the thumb is
              onClick={(e) => touch && !allRevealed && !(e.target as HTMLElement).closest('button, a') && revealNext()}
              className={`fc kind-${card.kind} ${allRevealed ? 'is-revealed' : ''} ${leaving ? `leave-${leaving === 1 ? 'left' : 'right'}` : ''}`}
            >
              <header className="fc-meta">
                <span className="fc-type"><Icon name={KIND[card.kind].icon} /> {KIND[card.kind].name}</span>
                <button className="fc-note" onClick={() => onOpenNote(card.note_id)} title={t('Notiz öffnen')}>
                  {card.note_title.trim() || t('Ohne Titel')}
                </button>
                <span className={`fc-state ${card.state === 0 ? 'new' : ''}`}>{card.state === 0 ? t('Neu') : card.lapses ? t('{n}× vergessen', { n: card.lapses }) : t('Wiederholung')}</span>
              </header>

              <CardBody card={card} revealed={revealed} allRevealed={allRevealed} reveal={reveal} />
              {allRevealed && card.data.source && <CardSource source={card.data.source} />}
              {allRevealed && !offline && card.kind !== 'occlusion' && <CardExplain key={card.id} card={card} onOpenNote={onOpenNote} />}
            </article>
          </div>

          <div className="study-actions">
            {failed && <p className="error-text study-error">{t('Bewertung nicht gespeichert – bitte noch einmal.')}</p>}
            {!allRevealed ? (
              <div className="reveal-row">
                {undo && (
                  <button className="touch-only study-undo" onClick={takeLast} aria-label={t('Letzte Bewertung zurücknehmen')}><Icon name="undo" /></button>
                )}
                <button className="reveal-btn" onClick={revealNext}>
                  {parts > 1 ? <>{t('Aufdecken')} <span className="reveal-count">{revealed.size + 1}/{parts}</span></> : t('Antwort zeigen')}
                  <kbd>{t('Leertaste')}</kbd>
                </button>
                {parts > 1 && (
                  <button className="link-btn" onClick={() => setRevealed(new Set(Array.from({ length: parts }, (_, i) => i)))}>
                    {t('alle')}
                  </button>
                )}
              </div>
            ) : (
              <div className="grade">
                {RATINGS.map(({ r, label, cls }) => (
                  <button key={r} className={`grade-btn ${cls}`} onClick={() => tapRate(r)}>
                    <span className="grade-label"><i />{label}</span>
                    <span className="grade-ivl">{card.intervals ? formatInterval(card.intervals[String(r) as '1']) : ''}</span>
                    <kbd>{r}</kbd>
                  </button>
                ))}
              </div>
            )}
          </div>
        </div>
      )}
    </div>
  )
}

function CardBody({ card, revealed, allRevealed, reveal }: { card: Card; revealed: Set<number>; allRevealed: boolean; reveal: (i: number) => void }) {
  if (card.kind === 'basic' || card.kind === 'reverse') {
    return (
      <div className="flip">
        <div className="flip-inner">
          <div className="face front">
            <div className={'fc-q' + long(card.front)}><MathText text={clean(card.front)} /></div>
          </div>
          <div className="face back" aria-hidden={!allRevealed}>
            <div className={'fc-q small' + long(card.front)}><MathText text={clean(card.front)} /></div>
            <div className="fc-rule" />
            <div className={'fc-a' + long(card.data.back ?? '')}><MathText text={clean(card.data.back ?? '')} /></div>
          </div>
        </div>
      </div>
    )
  }

  if (card.kind === 'cloze') {
    let gap = -1
    return (
      <div className="fc-body">
        <div className="fc-cloze">
          {card.data.segments!.map((s, i) => {
            if ('text' in s) return <span key={i}><MathText text={clean(s.text)} /></span>
            const g = ++gap
            return revealed.has(g) ? (
              <span key={i} className="gap open"><MathText text={clean(s.cloze)} /></span>
            ) : (
              <button key={i} className={`gap ${g === revealed.size ? 'next' : ''}`} onClick={() => reveal(g)} title={t('Aufdecken')}>
                <span><MathText text={clean(s.cloze)} /></span>
              </button>
            )
          })}
        </div>
      </div>
    )
  }

  if (card.kind === 'list') {
    return (
      <div className="fc-body">
        <div className="fc-q"><MathText text={clean(card.front)} /></div>
        <ol className="fc-list">
          {card.data.items!.map((item, i) => (
            <li key={i} className={revealed.has(i) ? 'open' : i === revealed.size ? 'next' : ''}>
              <span className="fc-num">{i + 1}</span>
              {revealed.has(i) ? (
                <span className="fc-item"><MathText text={clean(item)} /></span>
              ) : (
                <button className="fc-cover" onClick={() => reveal(i)} aria-label={t('Punkt {n} aufdecken', { n: i + 1 })} />
              )}
            </li>
          ))}
        </ol>
      </div>
    )
  }

  // occlusion
  return (
    <div className="fc-body">
      <div className="fc-image">
        <CardImage key={card.data.src} src={card.data.src} alt={card.front} />
        {maskOrder(card.data.masks).map((m, i) =>
          revealed.has(i) ? (
            <div key={m.id} className="fc-mask open" style={maskStyle(m)}>
              {m.label && <span>{m.label}</span>}
            </div>
          ) : (
            <button key={m.id} className={`fc-mask ${i === revealed.size ? 'next' : ''}`} style={maskStyle(m)} onClick={() => reveal(i)} aria-label={t('Bereich {n} aufdecken', { n: i + 1 })}>
              {i + 1}
            </button>
          ),
        )}
      </div>
    </div>
  )
}

function Summary({ ratings, noCards, examName, onAgain, onConfuse, onCreateNote, onDone }: { ratings: Rating[]; noCards: boolean; onCreateNote: () => void; examName?: string; onAgain: () => void; onConfuse?: () => void; onDone?: () => void }) {
  const confuse = onConfuse && <button className="link-btn" onClick={onConfuse}>{t('Ähnliche Karten üben')}</button>
  const n = ratings.length
  if (!n) {
    return (
      <div className="study-empty">
        <div className="study-empty-mark"><Icon name="cards" /></div>
        <h2>{noCards ? t('Noch keine Karteikarten') : examName ? t('Alles gelernt für {name}', { name: examName }) : t('Alles gelernt')}</h2>
        {noCards && <>
          <p>{t('Schreibe in einer Notiz')} <code>{t('Frage >> Antwort')}</code>{t(', schon kannst du sie lernen.')}</p>
          <button className="btn primary big" onClick={onCreateNote}>{t('Neue Notiz')}</button>
        </>}
        {confuse}
      </div>
    )
  }
  const counts = RATINGS.map(({ r }) => ratings.filter((x) => x === r).length)
  const known = Math.round(((counts[2] + counts[3]) / n) * 100)
  const R = 54, C = 2 * Math.PI * R
  let offset = 0
  return (
    <div className="study-summary">
      <svg viewBox="0 0 140 140" width="160" height="160" className="summary-ring" role="img" aria-label={t('{n}% gewusst', { n: known })}>
        <circle cx="70" cy="70" r={R} className="ring-track" />
        {RATINGS.map(({ cls }, i) => {
          const len = (counts[i] / n) * C
          const el = (
            <circle
              key={cls}
              cx="70"
              cy="70"
              r={R}
              className={`ring-seg ${cls}`}
              strokeDasharray={`${Math.max(0, len - 3)} ${C}`}
              strokeDashoffset={-offset}
            />
          )
          offset += len
          return counts[i] ? el : null
        })}
        <text x="70" y="68" textAnchor="middle" className="ring-big">{known}%</text>
        <text x="70" y="88" textAnchor="middle" className="ring-small">{t('gewusst')}</text>
      </svg>
      <h2>{n === 1 ? t('1 Karte gelernt') : t('{n} Karten gelernt', { n })}{examName ? ` · ${examName}` : ''}</h2>
      <div className="summary-legend">
        {RATINGS.map(({ label, cls }, i) => (
          <span key={cls} className={`${cls} ${counts[i] ? '' : 'none'}`}><i />{label} <b>{counts[i]}</b></span>
        ))}
      </div>
      {onDone ? <button className="reveal-btn" onClick={onDone}>{t('Fertig')}</button> : <button className="reveal-btn" onClick={onAgain}>{t('Nach neuen Karten suchen')}</button>}
      {/* a card that was forgotten is due again in a minute */}
      {onDone && counts[0] + counts[1] > 0 ? <button className="link-btn" onClick={onAgain}>{t('Schwierige noch einmal')}</button> : confuse}
    </div>
  )
}

/** The answer side as text, for the AI. */
function answerText(card: Card): { front: string; back: string } {
  if (card.kind === 'cloze') {
    const segs = card.data.segments ?? []
    return {
      front: segs.map((s) => ('cloze' in s ? '[…]' : s.text)).join(''),
      back: segs.map((s) => ('cloze' in s ? `**${s.cloze}**` : s.text)).join(''),
    }
  }
  if (card.kind === 'list') return { front: card.front, back: (card.data.items ?? []).map((i) => `- ${i}`).join('\n') }
  return { front: card.front, back: card.data.back ?? '' }
}

/** Opens the PDF at the place the card is about. */
function CardSource({ source }: { source: { url: string; label: string } }) {
  const target = pdfTarget(source.url, source.label)
  if (!target) return null
  return (
    <div className="fc-source">
      <button className="link-btn" onClick={() => openPdf(target)}><Icon name="text" /> {t('Quelle')}: {source.label.trim() || 'PDF'}</button>
    </div>
  )
}

/** "Explain" after the answer is shown – only with an AI set up. */
function CardExplain({ card, onOpenNote }: { card: Card; onOpenNote: (id: number) => void }) {
  const ai = useAi()
  const [text, setText] = useState('')
  const [state, setState] = useState<'idle' | 'busy' | 'done' | 'error'>('idle')
  const [error, setError] = useState('')
  if (!ai) return null
  const run = async () => {
    setState('busy')
    try {
      const md = await api.getMarkdown(card.note_id).then((n) => n.markdown).catch(() => '')
      const { front, back } = answerText(card)
      await chat(explainCard(front, back, titleOf(card.note_title), md), setText)
      setState('done')
    } catch (e) {
      setError((e as Error).message)
      setState('error')
    }
  }
  if (state === 'idle')
    return (
      <div className="fc-explain">
        <button className="link-btn ai-explain-btn" onClick={run} title={t('Warum ist das so? Die KI erklärt die Antwort mit der Notiz als Kontext.')}>
          ✦ {t('Erklären')}
        </button>
      </div>
    )
  return (
    <div className="fc-explain open">
      {state === 'busy' && !text && <p className="muted ai-thinking">{t('Denkt nach…')}</p>}
      {text && <Markdown text={text} onLink={() => onOpenNote(card.note_id)} />}
      {state === 'error' && <AiProblem message={error} retry={run} />}
    </div>
  )
}
