import { useBack } from '../back'
import AiProblem from '../ai/Problem'
import { useEffect, useRef, useState } from 'react'
import { chat, isReady, PROVIDERS, useAi } from '../ai/client'
import { titleOf, type NoteSummary } from '../api'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { pdfApi } from './api'
import { cardRequest, clozeMarkdown, hasCloze, parseCard, questionMarkdown, type CardKind } from './cards'
import NotePicker from './NotePicker'
import type { Quote } from './Viewer'
import { useDialog } from '../components/useDialog'

interface Props {
  pdf: string
  title: string
  quote: Quote
  notes: NoteSummary[]
  onSaved: (note: number) => void
  onClose: () => void
}

/** A flashcard about a place in a PDF, written by hand or suggested by the AI; nothing is saved before the button is pressed. */
export default function CardDialog({ pdf, title, quote, notes, onSaved, onClose }: Props) {
  const ai = useAi()
  const [kind, setKind] = useState<CardKind>('question')
  const [question, setQuestion] = useState('')
  const [answer, setAnswer] = useState(quote.text)
  const [cloze, setCloze] = useState(quote.text)
  const [where, setWhere] = useState(0) // note id, 0 = the note with the highlights of this PDF
  const [picking, setPicking] = useState(false)
  const [busy, setBusy] = useState<'' | 'ai' | 'save'>('')
  const [error, setError] = useState<string | null>(null)
  const area = useRef<HTMLTextAreaElement>(null)
  const stop = useRef<AbortController | null>(null)
  useEffect(() => () => stop.current?.abort(), [])
  useEffect(() => {
    if (picking) return
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && (e.stopPropagation(), onClose())
    window.addEventListener('keydown', esc, true)
    return () => window.removeEventListener('keydown', esc, true)
  }, [onClose, picking])

  const dialogBox = useDialog()
  useBack(onClose)

  const suggest = async () => {
    setBusy('ai')
    setError(null)
    stop.current = new AbortController()
    try {
      const card = parseCard(await chat(cardRequest(quote.text, title, kind), () => {}, stop.current.signal), kind)
      if (!card) setError(t('Die KI hat keine Karte geschrieben. Versuch es noch einmal oder schreib sie selbst.'))
      else if ('cloze' in card) setCloze(card.cloze)
      else {
        setQuestion(card.question)
        setAnswer(card.answer)
      }
    } catch (e) {
      if ((e as Error).name !== 'AbortError') setError((e as Error).message)
    } finally {
      setBusy('')
    }
  }

  const hide = () => {
    const el = area.current
    if (!el) return
    let [from, to] = [el.selectionStart, el.selectionEnd]
    while (from < to && /\s/.test(cloze[from])) from++
    while (to > from && /\s/.test(cloze[to - 1])) to--
    if (from === to || /[{}]/.test(cloze.slice(from, to))) return setError(t('Wähle im Text zuerst die Wörter aus, die verdeckt werden sollen.'))
    setError(null)
    setCloze(`${cloze.slice(0, from)}{{${cloze.slice(from, to)}}}${cloze.slice(to)}`)
  }

  const ready = kind === 'question' ? !!question.trim() && !!answer.trim() : hasCloze(cloze)
  const save = async () => {
    setBusy('save')
    setError(null)
    try {
      const { note_id } = await pdfApi.insert(pdf, where, quote, kind === 'question' ? questionMarkdown(question, answer) : clozeMarkdown(cloze))
      onSaved(note_id)
    } catch (e) {
      setError((e as Error).message)
      setBusy('')
    }
  }

  if (picking) return <NotePicker notes={notes} heading={t('In welche Notiz?')} onPick={(id) => (setWhere(id), setPicking(false))} onClose={() => setPicking(false)} />
  const note = notes.find((n) => n.id === where)
  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div className="modal ask-cards" ref={dialogBox} role="dialog" aria-modal="true" aria-label={t('Karteikarte machen')}>
        <header>
          <h2>{t('Karteikarte machen')}</h2>
          <button className="icon-btn" onClick={onClose} aria-label={t('Schließen')}><Icon name="x" /></button>
        </header>
        <div className="pdf-kind" role="radiogroup" aria-label={t('Art der Karte')}>
          <button role="radio" aria-checked={kind === 'question'} onClick={() => setKind('question')}>{t('Frage und Antwort')}</button>
          <button role="radio" aria-checked={kind === 'cloze'} onClick={() => setKind('cloze')}>{t('Lückentext')}</button>
        </div>
        {kind === 'question' ? (
          <>
            <label className="field">{t('Frage')}<textarea className="text-input" rows={2} autoFocus value={question} onChange={(e) => setQuestion(e.target.value)} /></label>
            <label className="field">{t('Antwort')}<textarea className="text-input" rows={4} value={answer} onChange={(e) => setAnswer(e.target.value)} /></label>
          </>
        ) : (
          <>
            <label className="field">{t('Text')}<textarea ref={area} className="text-input" rows={5} value={cloze} onChange={(e) => setCloze(e.target.value)} /></label>
            <div><button className="btn" onMouseDown={(e) => e.preventDefault()} onClick={hide}>{t('Ausgewählte Wörter verdecken')}</button></div>
          </>
        )}
        {isReady(ai) && (
          <div className="pdf-ai">
            <button className="btn" disabled={busy !== ''} onClick={() => void suggest()}>✦ {busy === 'ai' ? t('KI schreibt…') : t('Vorschlag der KI')}</button>
            <span className="muted small">{t('Dafür geht der markierte Text an {provider}.', { provider: ai.provider && ai.provider !== 'custom' ? t(PROVIDERS[ai.provider].label) : ai.base_url.replace(/^\w+:\/\//, '').split('/')[0] })}</span>
          </div>
        )}
        <p className="pdf-where">
          {t('Kommt in:')} <b>{note ? titleOf(note.title) : t('die Notiz mit den Markierungen dieses PDFs')}</b>{' '}
          <button className="link-btn" onClick={() => setPicking(true)}>{t('Ändern')}</button>
        </p>
        {error && <AiProblem message={error} />}
        <footer>
          <button className="btn" onClick={onClose}>{t('Abbrechen')}</button>
          <button className="btn primary" disabled={busy !== '' || !ready} onClick={() => void save()}>{t('Karte speichern')}</button>
        </footer>
      </div>
    </div>
  )
}
