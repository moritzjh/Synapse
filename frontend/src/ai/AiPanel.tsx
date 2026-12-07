import { useEffect, useRef, useState } from 'react'
import type { Editor } from '@tiptap/react'
import { api, semanticApi, titleOf, type NoteSummary } from '../api'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { chat, PROVIDERS, resolved, type AiConfig, type ChatMessage } from './client'
import Markdown from './Markdown'
import { BASE_SYSTEM, VAULT_RULES, context, task, vaultContext, type Action } from './prompts'

interface Props {
  ai: AiConfig
  noteId: number
  title: string
  notes: NoteSummary[]
  getEditor: () => Editor | null
  /** Saves pending edits so the AI sees the current text. */
  flush: () => Promise<void>
  onClose: () => void
  onOpenLink: (title: string) => void
}

const ACTIONS: { id: Exclude<Action, 'ask'>; label: string; icon: 'text' | 'spark' | 'cards' | 'target' }[] = [
  { id: 'summarize', label: 'Zusammenfassen', icon: 'text' },
  { id: 'simplify', label: 'Einfach erklären', icon: 'spark' },
  { id: 'cards', label: 'Karteikarten erstellen', icon: 'cards' },
  { id: 'quiz', label: 'Prüfungsfragen', icon: 'target' },
]

/** Context per note is capped so huge notes don't blow up the request. */
const MAX_NOTE_CHARS = 60_000
const VAULT_NOTES = 6

export default function AiPanel({ ai, noteId, title, notes, getEditor, flush, onClose, onOpenLink }: Props) {
  const [scope, setScope] = useState<'note' | 'vault'>('note')
  const [question, setQuestion] = useState('')
  const [history, setHistory] = useState<ChatMessage[]>([]) // follow-up questions keep the thread
  const [answer, setAnswer] = useState('')
  const [last, setLast] = useState<Action | null>(null)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const [inserted, setInserted] = useState(false)
  const [usedSelection, setUsedSelection] = useState(false)
  const [sources, setSources] = useState<string[]>([])
  const abort = useRef<AbortController | null>(null)
  const bottom = useRef<HTMLDivElement>(null)

  useEffect(() => () => abort.current?.abort(), [])
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && !busy && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [busy, onClose])

  const selection = () => {
    const ed = getEditor()
    if (!ed || ed.state.selection.empty) return ''
    const { from, to } = ed.state.selection
    return ed.state.doc.textBetween(from, to, '\n')
  }

  const run = async (action: Action, q = '') => {
    abort.current?.abort()
    const ctrl = new AbortController()
    abort.current = ctrl
    setBusy(true)
    setError(null)
    setInserted(false)
    setLast(action)
    setAnswer('')
    try {
      await flush()
      const sel = scope === 'note' ? selection() : ''
      setUsedSelection(!!sel)
      let ctx: string
      let system = BASE_SYSTEM()
      if (scope === 'vault') {
        const hits = await semanticApi.search(q || title).catch(() => [])
        const picked = hits.slice(0, VAULT_NOTES)
        const docs = await Promise.all(picked.map((h) => api.getMarkdown(h.id).then((n) => ({ title: titleOf(n.title), markdown: n.markdown.slice(0, MAX_NOTE_CHARS / 3) }))))
        setSources(docs.map((d) => d.title))
        ctx = vaultContext(docs)
        system += '\n' + VAULT_RULES
      } else {
        const md = (await api.getMarkdown(noteId)).markdown.slice(0, MAX_NOTE_CHARS)
        setSources([])
        ctx = context(titleOf(title), md, sel)
      }
      const prompt = `${ctx}\n\n${task(action, q, !!sel)}`
      // a follow-up question continues the conversation, any other action starts a new one
      const base: ChatMessage[] = action === 'ask' && history.length ? [...history, { role: 'user', content: q }] : [{ role: 'user', content: prompt }]
      const text = await chat(ai, { system, messages: base }, setAnswer, ctrl.signal)
      setHistory(action === 'ask' ? [...base, { role: 'assistant', content: text }] : [])
    } catch (e) {
      if (!ctrl.signal.aborted) setError((e as Error).message)
    } finally {
      if (abort.current === ctrl) setBusy(false)
    }
  }

  // Markdown answer → editor nodes (the backend's Markdown parser knows cards, math, tables)
  const insert = async (where: 'cursor' | 'end') => {
    const ed = getEditor()
    if (!ed || !answer) return
    let md = answer
    if (last === 'cards') md = `## ${t('Karteikarten')}\n\n${answer.trim()}`
    const res = await fetch('/api/markdown', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ markdown: md }) })
    if (!res.ok) return setError(await res.text())
    const { doc } = await res.json()
    const content = doc.content ?? []
    if (where === 'end') ed.chain().focus('end').insertContentAt(ed.state.doc.content.size, content).run()
    else ed.chain().focus().insertContent(content).run()
    setInserted(true)
  }

  useEffect(() => {
    if (busy) bottom.current?.scrollIntoView({ block: 'nearest' })
  }, [answer, busy])

  const insertable = last === 'cards' || last === 'summarize' || last === 'quiz' || last === 'simplify' || (last === 'ask' && scope === 'note')

  return (
    <aside className="ai-panel" aria-label={t('KI-Assistent')}>
      <header>
        <span className="ai-title"><Icon name="spark" /> {t('KI-Assistent')}</span>
        <div className="seg" role="group" aria-label={t('Kontext')}>
          <button className={scope === 'note' ? 'on' : ''} onClick={() => { setScope('note'); setHistory([]) }}>{t('Diese Notiz')}</button>
          <button className={scope === 'vault' ? 'on' : ''} onClick={() => { setScope('vault'); setHistory([]) }} disabled={!notes.length}>{t('Alle Notizen')}</button>
        </div>
        <button className="icon-btn" title={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
      </header>

      {scope === 'note' && (
        <div className="ai-actions">
          {ACTIONS.map((a) => (
            <button key={a.id} className="btn" disabled={busy} onClick={() => run(a.id)}>
              <Icon name={a.icon} /> {t(a.label)}
            </button>
          ))}
          <p className="muted ai-hint">{t('Mit markiertem Text bezieht sich alles nur auf die Markierung.')}</p>
        </div>
      )}

      <div className="ai-output">
        {!answer && !busy && !error && (
          <p className="muted">
            {scope === 'vault'
              ? t('Stell eine Frage – die KI sucht die passenden Notizen und antwortet mit Quellen.')
              : t('Wähle eine Aktion oder stell eine Frage zu dieser Notiz.')}
          </p>
        )}
        {busy && !answer && <p className="muted ai-thinking">{t('Denkt nach…')}</p>}
        {sources.length > 0 && (
          <div className="ai-sources">
            {t('Gelesen:')} {sources.map((s) => <button key={s} className="md-link" onClick={() => onOpenLink(s)}>{s}</button>)}
          </div>
        )}
        {answer && <Markdown text={answer} onLink={onOpenLink} />}
        {error && <p className="error-text">{error}</p>}
        <div ref={bottom} />
      </div>

      {answer && !busy && insertable && (
        <div className="ai-insert">
          {inserted ? (
            <span className="muted">✓ {t('Eingefügt')}</span>
          ) : last === 'cards' ? (
            <button className="btn primary" onClick={() => insert('end')}>{t('Karten an die Notiz anhängen')}</button>
          ) : (
            <>
              <button className="btn" onClick={() => insert(usedSelection ? 'cursor' : 'end')}>
                {usedSelection ? t('Markierung ersetzen') : t('An die Notiz anhängen')}
              </button>
              <button className="btn ghost" onClick={() => navigator.clipboard?.writeText(answer)}>{t('Kopieren')}</button>
            </>
          )}
        </div>
      )}

      <form
        className="ai-ask"
        onSubmit={(e) => {
          e.preventDefault()
          if (!question.trim() || busy) return
          run('ask', question.trim())
          setQuestion('')
        }}
      >
        <textarea
          rows={2}
          value={question}
          placeholder={history.length ? t('Nachfrage…') : scope === 'vault' ? t('Frage an alle Notizen…') : t('Frage zu dieser Notiz…')}
          onChange={(e) => setQuestion(e.target.value)}
          onKeyDown={(e) => {
            if (e.key === 'Enter' && !e.shiftKey) {
              e.preventDefault()
              e.currentTarget.form?.requestSubmit()
            }
          }}
        />
        {busy ? (
          <button type="button" className="btn" onClick={() => { abort.current?.abort(); setBusy(false) }}>{t('Stopp')}</button>
        ) : (
          <button type="submit" className="btn primary" disabled={!question.trim()}>{t('Fragen')}</button>
        )}
      </form>
      <p className="ai-foot muted">{t('Gesendet an {provider} mit deinem eigenen Schlüssel.', { provider: ai.provider === 'custom' ? hostOf(resolved(ai).baseUrl) : ai.provider ? t(PROVIDERS[ai.provider].label) : '' })}</p>
    </aside>
  )
}

function hostOf(url: string) {
  try {
    return new URL(url).host
  } catch {
    return url
  }
}
