import { useBack } from '../back'
import AiProblem from '../ai/Problem'
import { useCallback, useEffect, useRef, useState } from 'react'
import type { Tree } from '../api'
import { chat, PROVIDERS, resolved, useAi, kindOf } from '../ai/client'
import Markdown from '../ai/Markdown'
import { Icon } from '../components/Icons'
import { locale, t } from '../i18n'
import { buildRequest, citedNumbers, noteFromAnswer, tidyCitations } from './answer'
import { askApi, pdfUrl, sourceName, type AskMessage, type ChatSummary, type Passage, type Scope, type Sources } from './api'
import CardsDialog from './CardsDialog'
import type { Jump } from './jump'
import { openPdf } from './PdfViewer'
import { addPdf, readNewPdfs } from './pdfText'
import SourcePicker, { scopeLabel } from './SourcePicker'

interface Props {
  tree: Tree
  onOpenSource: (id: number, jump: Jump) => void
  onOpenNote: (id: number) => void
  onSettings: () => void
  onChanged: () => void
}

const PASSAGES = 8
const KEEP_CITED = 3 // passages of the last answer that stay available for "explain that again"
const CONSENT_KEY = 'synapse.ask.consent'

let lastChat: number | null = null // coming back from a source shows the same conversation

const samePassage = (a: Passage, b: Passage) => a.kind === b.kind && a.note_id === b.note_id && a.pdf === b.pdf && a.page === b.page && a.text === b.text

function hostOf(url: string) {
  try {
    return new URL(url).hostname
  } catch {
    return url
  }
}

function hasConsent(to: string): boolean {
  try {
    return localStorage.getItem(CONSENT_KEY) === to
  } catch {
    return false
  }
}

export default function AskPage({ tree, onOpenSource, onOpenNote, onSettings, onChanged }: Props) {
  const ai = useAi()
  const [messages, setMessages] = useState<AskMessage[]>([])
  const [scope, setScope] = useState<Scope>(null)
  const [input, setInput] = useState('')
  const [busy, setBusy] = useState<'search' | 'answer' | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [unanswered, setUnanswered] = useState<{ history: AskMessage[]; question: string } | null>(null)
  const [again, setAgain] = useState(false)
  const [sources, setSources] = useState<Sources | null>(null)
  const [reading, setReading] = useState<Record<string, string>>({})
  const [picking, setPicking] = useState(false)
  const [chats, setChats] = useState<ChatSummary[] | null>(null) // the list is open
  // found, but not sent yet: the user first sees what would leave the computer
  const [review, setReview] = useState<{ history: AskMessage[]; question: string; passages: Passage[] } | null>(null)
  const [consent, setConsent] = useState('') // given on this visit, in case it cannot be stored
  const shown = useRef<{ id: number | null }>({ id: null }) // the conversation on the screen; an answer keeps the one it belongs to
  const abort = useRef<AbortController | null>(null)
  const alive = useRef(true)
  const thread = useRef<HTMLDivElement>(null)
  const field = useRef<HTMLTextAreaElement>(null)

  const target = ai ? resolved(ai) : null
  const host = target ? hostOf(target.baseUrl) : ''
  const local = /^(localhost|127\.0\.0\.1|\[?::1\]?)$/.test(host)
  const provider = ai?.provider ? (ai.provider === 'custom' ? host : PROVIDERS[ai.provider].label) : ''
  const destination = `${ai?.provider}|${host}`
  const agreed = local || consent === destination || hasConsent(destination) // text may be sent there

  const loadSources = useCallback(() => askApi.sources().then((s) => alive.current && setSources(s)).catch(() => {}), [])
  const readPdfs = useCallback(async () => {
    await readNewPdfs((pdf, p, n) => alive.current && setReading((r) => ({ ...r, [pdf.name]: t('Seite {p} von {n} wird gelesen', { p, n }) })))
    if (alive.current) setReading({})
    await loadSources()
  }, [loadSources])

  const openChat = useCallback(async (id: number) => {
    abort.current?.abort()
    setChats(null)
    setReview(null)
    setError(null)
    try {
      const c = await askApi.chat(id)
      if (!alive.current) return
      shown.current = { id }
      lastChat = id
      setMessages(c.messages)
      setBusy(null)
      setScope(c.scope)
    } catch {
      lastChat = null
    }
  }, [])

  useEffect(() => {
    alive.current = true
    if (lastChat) void openChat(lastChat)
    void loadSources().then(readPdfs).catch(() => {})
    return () => {
      alive.current = false
      abort.current?.abort()
    }
  }, [openChat, loadSources, readPdfs])

  const pending = sources?.pending ?? 0
  useEffect(() => {
    if (!pending) return
    const timer = setTimeout(loadSources, 3000)
    return () => clearTimeout(timer)
  }, [pending, sources, loadSources])

  // follow the answer, unless the reader scrolled up
  const stick = useRef(true)
  useEffect(() => {
    const el = thread.current
    if (!el || !stick.current) return
    const last = messages[messages.length - 1]
    // a list of passages is read from the top, where the best one is
    if (!busy && !review && last?.role === 'assistant' && !last.ai) [...el.querySelectorAll('.ask-question')].pop()?.scrollIntoView({ block: 'start' })
    else el.scrollTop = el.scrollHeight
  }, [messages, busy, review])

  const save = async (to: { id: number | null }, all: AskMessage[]) => {
    const body = { title: all[0]?.content.replace(/\s+/g, ' ').slice(0, 120) ?? '', scope, messages: all }
    try {
      if (to.id) {
        await askApi.updateChat(to.id, body).catch(async (e) => {
          if (e.status !== 404) throw e
          to.id = (await askApi.createChat(body)).id // deleted elsewhere meanwhile
        })
      } else to.id = (await askApi.createChat(body)).id
      if (shown.current === to) lastChat = to.id
    } catch (e) {
      if (alive.current) setError(t('Die Unterhaltung wurde nicht gespeichert: {message}', { message: (e as Error).message }))
    }
  }

  const finish = async (all: AskMessage[], to = shown.current) => {
    if (shown.current === to) {
      setMessages(all)
      setBusy(null)
    }
    await save(to, all)
  }

  const answer = async (history: AskMessage[], question: string, passages: Passage[]) => {
    const to = shown.current
    setReview(null)
    setBusy('answer')
    const ctrl = (abort.current = new AbortController())
    const asked: AskMessage[] = [...history, { role: 'user', content: question }]
    let text = ''
    setMessages([...asked, { role: 'assistant', content: '', passages, ai: true }])
    try {
      await chat(
        buildRequest(history, question, passages),
        (full) => {
          text = full
          if (alive.current && !ctrl.signal.aborted) setMessages([...asked, { role: 'assistant', content: full, passages, ai: true }])
        },
        ctrl.signal,
      )
      if (!text.trim()) throw new Error(t('Die KI hat nichts geantwortet.'))
      await finish([...asked, { role: 'assistant', content: text, passages, ai: true }], to)
    } catch (e) {
      // what has arrived so far is worth keeping
      if (text.trim()) await finish([...asked, { role: 'assistant', content: text, passages, ai: true, stopped: true }], to)
      else if (shown.current !== to) return // another conversation was opened meanwhile
      else if (kindOf((e as Error).message) && kindOf((e as Error).message) !== 'declined') {
        showPassages(history, question, passages) // the places found help without the AI, too
        setUnanswered({ history, question })
      }
      else {
        setMessages(history)
        setInput(question)
        setBusy(null)
      }
      if ((e as Error).name !== 'AbortError') setError((e as Error).message)
    }
  }

  const showPassages = (history: AskMessage[], question: string, passages: Passage[]) => {
    setReview(null)
    // poor matches only help when there is nothing better
    const good = passages.filter((p) => !p.weak)
    void finish([...history, { role: 'user', content: question }, { role: 'assistant', content: '', passages: good.length ? good : passages.slice(0, 3) }])
  }

  const send = async (earlier?: { history: AskMessage[]; question: string }) => {
    const question = (earlier?.question ?? input).trim().slice(0, 4000)
    if (!question || busy || review) return
    const history = earlier?.history ?? messages
    const previous = [...history].reverse()
    if (!earlier) setInput('')
    setError(null)
    setUnanswered(null)
    setBusy('search')
    stick.current = true
    setMessages([...history, { role: 'user', content: question }])
    const ctrl = (abort.current = new AbortController())
    const to = shown.current
    try {
      // Follow-ups like "and why?" need the question before. Without AI every question is a search of its own.
      const context = !ai ? undefined : previous.find((m) => m.role === 'user')?.content.slice(0, 1500)
      const found = (await askApi.search({ question, context, scope, limit: PASSAGES }, ctrl.signal)).passages
      if (!ai) return showPassages(history, question, found)
      const last = previous.find((m) => m.ai)
      const cited = last ? citedNumbers(tidyCitations(last.content, last.passages?.length ?? 0)).slice(0, KEEP_CITED).map((n) => last.passages![n - 1]) : []
      const passages = [...found, ...cited.filter((c) => !found.some((f) => samePassage(f, c)))]
      if (!passages.length) return showPassages(history, question, [])
      if (agreed) return void answer(history, question, passages)
      setBusy(null)
      setReview({ history, question, passages })
    } catch (e) {
      if (shown.current !== to) return
      setMessages(history)
      setInput(question)
      setBusy(null)
      if ((e as Error).name !== 'AbortError') setError((e as Error).message)
    }
  }

  // The same question once more, after the page knows which AI is used now: a new one needs consent of its own.
  useEffect(() => {
    if (!again || !unanswered) return
    setAgain(false)
    void send(unanswered)
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [again])

  const agree = () => {
    if (!review) return
    setConsent(destination)
    try {
      localStorage.setItem(CONSENT_KEY, destination)
    } catch {
      /* asked again next time */
    }
    void answer(review.history, review.question, review.passages)
  }

  const fresh = () => {
    abort.current?.abort()
    shown.current = { id: null }
    lastChat = null
    setMessages([])
    setReview(null)
    setError(null)
    setUnanswered(null)
    setChats(null)
    setBusy(null)
    field.current?.focus()
  }

  const open = (p: Passage) => {
    if (p.kind === 'pdf') return openPdf({ url: pdfUrl(p.pdf ?? ''), title: p.title, page: p.page ?? 1, text: p.text })
    if (!tree.notes.some((n) => n.id === p.note_id)) return setError(t('Diese Notiz gibt es nicht mehr.'))
    onOpenSource(p.note_id!, { text: p.text, anchor: p.anchor, heading: p.heading })
  }

  const openByTitle = (title: string) => {
    const note = tree.notes.find((n) => n.title.toLowerCase() === title.split('#')[0].trim().toLowerCase())
    if (note) onOpenNote(note.id)
  }

  const label = scopeLabel(scope, tree, sources?.pdfs ?? [])
  const empty = !messages.length

  return (
    <div className="ask">
      <div className="ask-top">
        <h1>{t('Notizen fragen')}</h1>
        <button className="btn ghost" aria-expanded={!!chats} onClick={() => (chats ? setChats(null) : askApi.chats().then(setChats).catch((e) => setError(e.message)))}>
          <Icon name="clock" /> {t('Verlauf')}
        </button>
        <button className="btn ghost" onClick={fresh} disabled={empty && !review}>
          <Icon name="plus" /> {t('Neu')}
        </button>
      </div>

      {chats && (
        <History
          chats={chats} current={shown.current.id} onOpen={openChat} onClose={() => setChats(null)}
          onDelete={async (c) => {
            if (!confirm(t('Unterhaltung „{title}“ löschen?', { title: c.title }))) return
            try {
              await askApi.deleteChat(c.id)
              setChats((all) => all && all.filter((x) => x.id !== c.id))
              if (c.id === shown.current.id) fresh()
            } catch (e) {
              setError((e as Error).message)
            }
          }}
        />
      )}

      <div
        className="ask-thread" ref={thread} aria-live="polite"
        onScroll={(e) => (stick.current = e.currentTarget.scrollHeight - e.currentTarget.scrollTop - e.currentTarget.clientHeight < 80)}
      >
        <div className="ask-col">
          {empty && (
            <div className="ask-empty">
              <h2>{t('Frag deine Notizen und PDFs')}</h2>
              <p>
                {ai
                  ? t('Die Antwort stützt sich nur auf deine Unterlagen und nennt zu jeder Aussage die Stelle, an der sie steht.')
                  : t('Synapse zeigt dir die passenden Stellen.')}
              </p>
              {ai ? (
                <p className="ask-privacy">
                  <Icon name="target" />
                  <span>
                    {local
                      ? t('Deine KI läuft lokal ({host}): Fragen und Textstellen gehen an kein anderes Unternehmen.', { host })
                      : t('An {provider} gehen nur deine Frage, diese Unterhaltung und die paar Textstellen, die dazu gefunden wurden – nicht deine ganzen Notizen. Vor der ersten Frage siehst du sie.', { provider })}
                  </span>
                </p>
              ) : (
                <p className="ask-privacy">
                  <Icon name="spark" />
                  <span>
                    {t('Mit einer KI bekommst du ausformulierte Antworten mit Quellenangaben.')}{' '}
                    <button className="md-link" onClick={onSettings}>{t('KI einrichten')}</button>
                  </span>
                </p>
              )}
            </div>
          )}

          {messages.map((m, i) =>
            m.role === 'user' ? (
              <div key={i} className="ask-question">{m.content}</div>
            ) : (
              <Answer
                key={i}
                message={m}
                question={messages[i - 1]?.content ?? ''}
                streaming={busy === 'answer' && i === messages.length - 1}
                canMakeCards={!!ai && agreed}
                tree={tree}
                onOpen={open}
                onOpenNote={onOpenNote}
                onLink={openByTitle}
                onChanged={onChanged}
                onError={setError}
              />
            ),
          )}

          {busy === 'search' && <p className="muted ai-thinking">{t('Sucht passende Stellen…')}</p>}

          {review && (
            <section className="ask-review">
              <h3>{t('Das geht an {provider}', { provider })}</h3>
              <p>
                {t('Deine Frage und diese {n} Stellen verlassen deinen Computer, sonst nichts aus deinen Notizen. Bei Nachfragen kommt die bisherige Unterhaltung dazu. Ab jetzt wird nicht mehr nachgefragt.', { n: review.passages.length })}
              </p>
              <PassageList passages={review.passages} onOpen={open} />
              <div className="ask-actions">
                <button className="btn primary" autoFocus onClick={agree}>{t('Einverstanden, senden')}</button>
                <button className="btn" onClick={() => showPassages(review.history, review.question, review.passages)}>{t('Nur die Stellen zeigen')}</button>
              </div>
            </section>
          )}
        </div>
      </div>

      <form
        className="ask-composer"
        onSubmit={(e) => {
          e.preventDefault()
          void send()
        }}
      >
        <div className="ask-col">
          {error && (
            <AiProblem message={error} onClose={() => setError(null)} retry={unanswered ? () => setAgain(true) : undefined} />
          )}
          <div className="ask-box">
            <textarea
              ref={field} rows={2} autoFocus value={input} maxLength={4000}
              aria-label={t('Deine Frage')}
              placeholder={empty ? t('z. B. „Was sind die Aufgaben des Zellkerns?“') : ai ? t('Nachfrage…') : t('Nächste Frage…')}
              onChange={(e) => setInput(e.target.value)}
              onKeyDown={(e) => {
                if (e.key === 'Enter' && !e.shiftKey && !e.nativeEvent.isComposing) {
                  e.preventDefault()
                  void send()
                }
              }}
            />
            <div className="ask-box-row">
              <button type="button" className={`ask-scope ${scope ? 'on' : ''}`} title={t('Worin soll gesucht werden?')} onClick={() => setPicking(true)}>
                <Icon name="folder" /> <span>{label}</span> <Icon name="chevron" />
              </button>
              {busy ? (
                <button type="button" className="btn" onClick={() => abort.current?.abort()}>{t('Stopp')}</button>
              ) : (
                <button type="submit" className="btn primary" disabled={!input.trim() || !!review}>{t('Fragen')}</button>
              )}
            </div>
          </div>
          <p className="ask-foot muted">
            {pending > 0
              ? t('Der Suchindex wird noch aufgebaut ({n} übrig). Fragen geht schon, findet aber vielleicht noch nicht alles.', { n: pending.toLocaleString(locale) })
              : ai
                ? t('Antwort von {provider}. KI kann sich irren – ein Klick auf eine Zahl zeigt die Stelle.', { provider })
                : t('Ohne KI: Suche auf deinem Computer.')}
          </p>
        </div>
      </form>

      {picking && (
        <SourcePicker
          tree={tree} pdfs={sources?.pdfs ?? []} scope={scope} reading={reading} onChange={setScope} onClose={() => setPicking(false)}
          onAddPdf={async (files) => {
            const names: string[] = []
            try {
              for (const f of files) names.push(await addPdf(f))
            } finally {
              if (names.length) {
                setScope((s) => ({ ...s, pdfs: [...(s?.pdfs ?? []), ...names] }))
                await loadSources()
                void readPdfs().catch(() => {})
              }
            }
          }}
        />
      )}
    </div>
  )
}

function Answer({ message, question, streaming, canMakeCards, tree, onOpen, onOpenNote, onLink, onChanged, onError }: {
  message: AskMessage
  question: string
  streaming: boolean
  canMakeCards: boolean
  tree: Tree
  onOpen: (p: Passage) => void
  onOpenNote: (id: number) => void
  onLink: (title: string) => void
  onChanged: () => void
  onError: (e: string) => void
}) {
  const [saved, setSaved] = useState<number | 'saving' | null>(null)
  const [cards, setCards] = useState(false)
  const passages = message.passages ?? []
  const text = tidyCitations(message.content, passages.length, streaming)
  const cited = citedNumbers(text)

  const cite = (numbers: number[]) =>
    numbers.filter((n) => passages[n - 1]).map((n) => (
      <button key={n} className="cite" title={`${sourceName(passages[n - 1])}\n${passages[n - 1].text.slice(0, 200)}`} aria-label={t('Quelle {n}: {name}', { n, name: sourceName(passages[n - 1]) })} onClick={() => onOpen(passages[n - 1])}>
        {n}
      </button>
    ))

  const saveNote = async () => {
    setSaved('saving')
    try {
      const res = await fetch('/api/notes', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ title: question.replace(/\s+/g, ' ').slice(0, 120), markdown: noteFromAnswer(message) }),
      })
      if (!res.ok) throw new Error((await res.json().catch(() => ({}))).error ?? res.statusText)
      setSaved((await res.json()).id)
      onChanged()
    } catch (e) {
      setSaved(null)
      onError((e as Error).message)
    }
  }

  const actions = !streaming && passages.length > 0 && (
    <div className="ask-actions">
      {typeof saved === 'number' ? (
        <button className="btn ghost" onClick={() => onOpenNote(saved)}><Icon name="note" /> {t('Gespeichert – Notiz öffnen')}</button>
      ) : (
        <button className="btn ghost" disabled={saved === 'saving'} onClick={saveNote}><Icon name="note" /> {t('Als Notiz speichern')}</button>
      )}
      {canMakeCards && <button className="btn ghost" onClick={() => setCards(true)}><Icon name="cards" /> {t('Karten daraus machen')}</button>}
    </div>
  )
  const dialog = cards && (
    <CardsDialog question={question} answer={text} passages={passages} cited={cited} tree={tree} onOpenNote={onOpenNote} onChanged={onChanged} onClose={() => setCards(false)} />
  )

  if (!message.ai) {
    const unsure = passages.every((p) => p.weak)
    return (
      <div className="ask-answer">
        <p className="ask-lead">
          {!passages.length
            ? t('Dazu wurde in den gewählten Quellen nichts gefunden.')
            : unsure
              ? t('Nichts passt wirklich gut. Am ehesten diese Stellen:')
              : t('Diese Stellen passen am besten:')}
        </p>
        <PassageList passages={passages} onOpen={onOpen} />
        {actions}
        {dialog}
      </div>
    )
  }

  return (
    <div className="ask-answer">
      {text.trim() ? <Markdown text={text} onLink={onLink} cite={cite} /> : <p className="muted ai-thinking">{t('Liest {n} Stellen…', { n: passages.length })}</p>}
      {!streaming && message.stopped && <p className="muted">{t('Hier abgebrochen.')}</p>}
      {!streaming && cited.length === 0 && <p className="ask-uncited">{t('Diese Antwort nennt keine Stelle aus deinen Quellen. Verlass dich nicht darauf.')}</p>}
      {!streaming && cited.length > 0 && (
        <ol className="ask-cited" aria-label={t('Quellen')}>
          {cited.map((n) => (
            <li key={n}>
              <button onClick={() => onOpen(passages[n - 1])}>
                <span className="cite">{n}</span> {sourceName(passages[n - 1])}
              </button>
            </li>
          ))}
        </ol>
      )}
      {!streaming && (
        <details className="ask-sent">
          <summary>{t('Alle {n} Stellen, die die KI bekommen hat', { n: passages.length })}</summary>
          <PassageList passages={passages} onOpen={onOpen} numbered />
        </details>
      )}
      {actions}
      {dialog}
    </div>
  )
}

function PassageList({ passages, onOpen, numbered }: { passages: Passage[]; onOpen: (p: Passage) => void; numbered?: boolean }) {
  return (
    <ul className="ask-passages">
      {passages.map((p, i) => (
        <li key={i}>
          <button onClick={() => onOpen(p)}>
            <b>
              {numbered ? <span className="cite">{i + 1}</span> : <Icon name={p.kind === 'pdf' ? 'text' : 'note'} />}
              {sourceName(p)}
              {p.folder && <small>{p.folder.split('/').join(' › ')}</small>}
            </b>
            <span>{p.text}</span>
          </button>
        </li>
      ))}
    </ul>
  )
}

function History({ chats, current, onOpen, onDelete, onClose }: {
  chats: ChatSummary[]
  current: number | null
  onOpen: (id: number) => void
  onDelete: (c: ChatSummary) => void
  onClose: () => void
}) {
  useBack(onClose)
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [onClose])
  return (
    <div className="ask-history">
      {!chats.length && <p className="muted">{t('Noch keine Unterhaltungen.')}</p>}
      {chats.map((c) => (
        <div key={c.id} className={c.id === current ? 'on' : ''}>
          <button className="ask-history-open" onClick={() => onOpen(c.id)}>
            <span>{c.title || t('Ohne Titel')}</span>
            <small>{new Date(c.updated_at).toLocaleDateString(locale, { day: 'numeric', month: 'short' })}</small>
          </button>
          <button className="icon-btn" aria-label={t('Unterhaltung löschen')} title={t('Löschen')} onClick={() => onDelete(c)}><Icon name="trash" /></button>
        </div>
      ))}
    </div>
  )
}
