import { useBack } from '../back'
import AiProblem from './Problem'
import { Fragment, useEffect, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react'
import type { Editor } from '@tiptap/react'
import { api, semanticApi, titleOf, type NoteSummary } from '../api'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { chat, PROVIDERS, type AiConfig } from './client'
import Markdown from './Markdown'
import { applyEdit, displayText, markdownToDoc, parseEdits, replaceDoc, revealText, withoutNewImages } from './edits'
import { chatSystem, STARTERS, vaultSystem } from './prompts'
import type { Doc } from '../editor/doc'
import { historyApi } from '../history/api'

export interface AiRequest {
  /** sent as the student's message */
  prompt: string
  /** shown in the thread instead of the prompt */
  label: string
  nonce: number
}

interface Props {
  ai: AiConfig
  noteId: number
  title: string
  notes: NoteSummary[]
  editor: Editor | null
  /** Saves pending edits so the AI sees the current text. */
  flush: () => Promise<void>
  /** A request from elsewhere (e.g. "Explain" on selected text). */
  request: AiRequest | null
  onClose: () => void
  onOpenLink: (title: string) => void
}

interface EditResult {
  ok: boolean
  text: string
}

interface Message {
  role: 'user' | 'assistant'
  content: string
  label?: string
  selection?: string
  edits?: EditResult[]
  /** the note before this answer changed it */
  undo?: Doc
  undone?: boolean
  sources?: string[]
}

const VAULT_NOTES = 6

function selectionOf(editor: Editor | null): string {
  if (!editor || editor.state.selection.empty) return ''
  const { from, to } = editor.state.selection
  return editor.state.doc.textBetween(from, to, '\n').trim()
}

export default function AiPanel({ ai, noteId, title, notes, editor, flush, request, onClose, onOpenLink }: Props) {
  const [scope, setScope] = useState<'note' | 'vault'>('note')
  const [input, setInput] = useState('')
  const [thread, setThread] = useState<Message[]>([])
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const [selection, setSelection] = useState(() => selectionOf(editor))
  const abort = useRef<AbortController | null>(null)
  const bottom = useRef<HTMLDivElement>(null)
  const handled = useRef(0)
  useBack(onClose)

  useEffect(() => () => abort.current?.abort(), [])
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && !busy && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [busy, onClose])

  // the panel always knows what is selected in the note
  useEffect(() => {
    if (!editor) return
    const update = () => setSelection(selectionOf(editor))
    editor.on('selectionUpdate', update)
    return () => void editor.off('selectionUpdate', update)
  }, [editor])

  useEffect(() => {
    bottom.current?.scrollIntoView({ block: 'end' })
  }, [thread, busy])

  const patchLast = (patch: Partial<Message>) =>
    setThread((th) => (th.length ? [...th.slice(0, -1), { ...th[th.length - 1], ...patch }] : th))

  const send = async (prompt: string, label?: string) => {
    if (busy || !prompt.trim()) return
    abort.current?.abort()
    const ctrl = new AbortController()
    abort.current = ctrl
    setBusy(true)
    setError(null)
    const sel = scope === 'note' ? selection : ''
    const user: Message = { role: 'user', content: prompt, label, selection: sel || undefined }
    const history = [...thread.filter((m) => !(m.role === 'assistant' && !m.content)), user]
    setThread([...history, { role: 'assistant', content: '' }])
    try {
      await flush()
      let system: string
      let sources: string[] | undefined
      if (scope === 'vault') {
        const hits = await semanticApi.search(prompt).catch(() => [])
        const docs = await Promise.all(
          hits.slice(0, VAULT_NOTES).map((h) => api.getMarkdown(h.id).then((n) => ({ title: titleOf(n.title), markdown: n.markdown }))),
        )
        sources = docs.map((d) => d.title)
        system = vaultSystem(docs)
      } else {
        system = chatSystem(titleOf(title), (await api.getMarkdown(noteId)).markdown, sel)
      }

      // apply each finished <edit> block right away, in order
      const asked = history.map((m) => (m.role === 'user' ? m.content : '')).join('\n')
      let applied = 0
      let undo: Doc | undefined
      const results: EditResult[] = []
      let queue = Promise.resolve()
      const applyNew = (text: string) => {
        if (scope !== 'note' || !editor) return
        const { blocks } = parseEdits(text)
        for (; applied < blocks.length; applied++) {
          const block = blocks[applied]
          queue = queue.then(async () => {
            // with what the person typed while the answer was arriving; whoever types right now is waited for
            let next: Doc | null
            for (;;) {
              const seen = editor.state.doc
              await flush()
              const markdown = applyEdit((await api.getMarkdown(noteId)).markdown, block)
              next = markdown === null ? null : withoutNewImages(await markdownToDoc(markdown), seen.toJSON(), asked)
              if (next && !undo) await historyApi.keep(noteId, 'ai').catch(() => {})
              if (ctrl.signal.aborted || editor.isDestroyed) return
              if (editor.state.doc.eq(seen)) break
              await new Promise((done) => setTimeout(done, 300))
            }
            if (next === null) {
              results.push({ ok: false, text: block.find })
            } else {
              undo ??= editor.getJSON() as Doc
              replaceDoc(editor, next)
              revealText(editor, block.replace || block.find)
              results.push({ ok: true, text: block.replace })
            }
            patchLast({ edits: [...results], undo })
          })
        }
      }

      const messages = history.map((m) => ({ role: m.role, content: m.role === 'user' && m.selection ? `${m.content}\n\n(Selected: ${m.selection})` : m.content }))
      const text = await chat(
        { system, messages, maxTokens: 8000 },
        (full) => {
          patchLast({ content: full, sources })
          applyNew(full)
        },
        ctrl.signal,
      )
      applyNew(text)
      await queue
      if (results.length) await flush()
    } catch (e) {
      if (!ctrl.signal.aborted) setError((e as Error).message)
      setThread((th) => (th.length && th[th.length - 1].role === 'assistant' && !th[th.length - 1].content ? th.slice(0, -1) : th))
    } finally {
      if (abort.current === ctrl) setBusy(false)
    }
  }

  // "Explain" etc. from the editor
  useEffect(() => {
    if (request && request.nonce !== handled.current) {
      handled.current = request.nonce
      setScope('note')
      void send(request.prompt, request.label)
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [request])

  const undo = (i: number) => {
    const m = thread[i]
    if (!editor || !m.undo) return
    replaceDoc(editor, m.undo)
    setThread((th) => th.map((x, j) => (j === i ? { ...x, undone: true } : x)))
    void flush()
  }

  const provider = ai.provider === 'custom' ? hostOf(ai.base_url) : ai.provider ? t(PROVIDERS[ai.provider].label) : ''

  return (
    <aside className="ai-panel" aria-label={t('KI-Assistent')}>
      <PanelResizer />
      <header>
        <span className="ai-title"><Icon name="spark" /> {t('KI')}</span>
        <div className="seg" role="group" aria-label={t('Kontext')}>
          <button className={scope === 'note' ? 'on' : ''} onClick={() => setScope('note')}>{t('Diese Notiz')}</button>
          <button className={scope === 'vault' ? 'on' : ''} onClick={() => setScope('vault')} disabled={!notes.length}>{t('Alle Notizen')}</button>
        </div>
        {thread.length > 0 && !busy && (
          <button className="icon-btn" title={t('Neues Gespräch')} onClick={() => { setThread([]); setError(null) }}><Icon name="plus" /></button>
        )}
        <button className="icon-btn" title={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
      </header>

      <div className="ai-thread">
        {thread.length === 0 && (
          <div className="ai-empty">
            <p className="muted">
              {scope === 'vault'
                ? t('Frag etwas – die KI sucht die passenden Notizen und nennt ihre Quellen.')
                : t('Frag etwas zu dieser Notiz, lass dir etwas erklären oder bitte die KI, die Notiz zu ändern.')}
            </p>
            {scope === 'note' && (
              <div className="ai-starters">
                <button onClick={() => send(t(STARTERS.cards), t('Karteikarten erstellen'))}><Icon name="cards" /> {t('Karteikarten erstellen')}</button>
                <button onClick={() => send(t(STARTERS.summary), t('Zusammenfassen'))}><Icon name="text" /> {t('Zusammenfassen')}</button>
                <button onClick={() => send(t(STARTERS.quiz), t('Frag mich ab'))}><Icon name="target" /> {t('Frag mich ab')}</button>
                <button onClick={() => send(t(STARTERS.simpler), t('Einfacher erklären'))}><Icon name="spark" /> {t('Einfacher erklären')}</button>
              </div>
            )}
          </div>
        )}
        {thread.map((m, i) =>
          m.role === 'user' ? (
            <div key={i} className="ai-msg user">
              {m.selection && <div className="ai-quote">{t('„{title}“', { title: clip(m.selection, 140) })}</div>}
              {m.label ?? m.content}
            </div>
          ) : (
            <div key={i} className="ai-msg assistant">
              {m.sources && m.sources.length > 0 && (
                <div className="ai-sources">
                  {t('Gelesen:')} {m.sources.map((s) => <button key={s} className="md-link" onClick={() => onOpenLink(s)}>{s}</button>)}
                </div>
              )}
              {!m.content && busy && i === thread.length - 1 ? (
                <p className="muted ai-thinking">{t('Denkt nach…')}</p>
              ) : (
                <AnswerBody text={m.content} edits={m.edits ?? []} onLink={onOpenLink} />
              )}
              {m.undo && (
                <div className="ai-undo">
                  {m.undone ? (
                    <span className="muted small">{t('Rückgängig gemacht')}</span>
                  ) : (
                    <button className="btn small" disabled={busy && i === thread.length - 1} onClick={() => undo(i)}>{t('Änderungen rückgängig')}</button>
                  )}
                </div>
              )}
            </div>
          ),
        )}
        {error && <AiProblem message={error} onClose={() => setError(null)} />}
        <div ref={bottom} />
      </div>

      <form
        className="ai-ask"
        onSubmit={(e) => {
          e.preventDefault()
          const q = input.trim()
          if (!q || busy) return
          setInput('')
          void send(q)
        }}
      >
        {scope === 'note' && (
          <div className="ai-context" title={t('Das sieht die KI')}>
            <Icon name="text" /> <span className="ai-context-note">{titleOf(title) || t('Unbenannt')}</span>
            {selection && <span className="ai-context-sel">+ {t('Markierung')} {t('„{title}“', { title: clip(selection, 32) })}</span>}
          </div>
        )}
        <div className="ai-ask-row">
          <textarea
            rows={2}
            value={input}
            placeholder={scope === 'vault' ? t('Frage an alle Notizen…') : selection ? t('Frage zur Markierung oder „mach das kürzer“…') : t('Frage oder Änderungswunsch…')}
            onChange={(e) => setInput(e.target.value)}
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
            <button type="submit" className="btn primary" disabled={!input.trim()}>{t('Senden')}</button>
          )}
        </div>
      </form>
      <p className="ai-foot muted">{t('Über Synapse an {provider}, mit deinem Schlüssel.', { provider })}</p>
    </aside>
  )
}

/** The answer with ⟦edit:n⟧ markers rendered as small "changed" chips. */
function AnswerBody({ text, edits, onLink }: { text: string; edits: EditResult[]; onLink: (title: string) => void }) {
  const parts = displayText(text).split(/⟦edit:(\d+|…)⟧/)
  return (
    <>
      {parts.map((p, i) =>
        i % 2 === 0 ? (
          p.trim() ? <Markdown key={i} text={p} onLink={onLink} /> : <Fragment key={i} />
        ) : (
          <EditChip key={i} result={p === '…' ? undefined : edits[Number(p)]} pending={p === '…'} />
        ),
      )}
    </>
  )
}

function EditChip({ result, pending }: { result?: EditResult; pending: boolean }) {
  if (pending || !result) return <div className="ai-edit pending">✎ {t('Ändert die Notiz…')}</div>
  if (!result.ok) return <div className="ai-edit failed" title={result.text}>⚠ {t('Stelle nicht gefunden – nichts geändert')}</div>
  return (
    <div className="ai-edit" title={result.text}>
      ✓ {result.text.trim() ? t('Notiz geändert') : t('Text entfernt')}
      {result.text.trim() && <span className="ai-edit-text">{clip(result.text.replace(/^#+\s*/gm, ''), 90)}</span>}
    </div>
  )
}

function clip(s: string, n: number) {
  const one = s.replace(/\s+/g, ' ').trim()
  return one.length > n ? one.slice(0, n - 1) + '…' : one
}

function hostOf(url: string) {
  try {
    return new URL(url).host
  } catch {
    return url
  }
}

// ---------------------------------------------------------------- width

const WIDTH_KEY = 'synapse.ai-width'
const DEFAULT_WIDTH = 400
const clampWidth = (w: number) => Math.round(Math.max(320, Math.min(w, Math.max(320, window.innerWidth - 640), 960)))
const setWidth = (w: number) => document.documentElement.style.setProperty('--ai-w', `${clampWidth(w)}px`)

/** The left edge of the panel: drag to make it wider, double-click for the default width. */
function PanelResizer() {
  const [dragging, setDragging] = useState(false)
  useEffect(() => {
    let saved = DEFAULT_WIDTH
    try {
      saved = Number(localStorage.getItem(WIDTH_KEY)) || DEFAULT_WIDTH
    } catch {
      /* storage unavailable */
    }
    setWidth(saved)
    const onResize = () => setWidth(parseFloat(getComputedStyle(document.documentElement).getPropertyValue('--ai-w')) || DEFAULT_WIDTH)
    window.addEventListener('resize', onResize)
    return () => window.removeEventListener('resize', onResize)
  }, [])

  const save = (w: number) => {
    try {
      localStorage.setItem(WIDTH_KEY, String(clampWidth(w)))
    } catch {
      /* storage unavailable */
    }
  }

  const onPointerDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0) return
    e.preventDefault()
    const el = e.currentTarget
    el.setPointerCapture(e.pointerId)
    setDragging(true)
    const move = (ev: PointerEvent) => setWidth(window.innerWidth - ev.clientX)
    const up = (ev: PointerEvent) => {
      el.removeEventListener('pointermove', move)
      el.removeEventListener('pointerup', up)
      el.removeEventListener('pointercancel', up)
      setDragging(false)
      save(window.innerWidth - ev.clientX)
    }
    el.addEventListener('pointermove', move)
    el.addEventListener('pointerup', up)
    el.addEventListener('pointercancel', up)
  }

  const onKeyDown = (e: ReactKeyboardEvent<HTMLDivElement>) => {
    if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight') return
    e.preventDefault()
    const now = parseFloat(getComputedStyle(document.documentElement).getPropertyValue('--ai-w')) || DEFAULT_WIDTH
    const w = now + (e.key === 'ArrowLeft' ? 40 : -40)
    setWidth(w)
    save(w)
  }

  return (
    <div
      className={`ai-resize ${dragging ? 'on' : ''}`}
      role="separator"
      aria-orientation="vertical"
      aria-label={t('Breite ändern')}
      title={t('Ziehen, um die Breite zu ändern (Doppelklick: Standard)')}
      tabIndex={0}
      onPointerDown={onPointerDown}
      onDoubleClick={() => {
        setWidth(DEFAULT_WIDTH)
        save(DEFAULT_WIDTH)
      }}
      onKeyDown={onKeyDown}
    />
  )
}
