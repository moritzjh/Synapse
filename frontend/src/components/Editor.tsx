import { usePhone } from '../useMedia'
import { useBrain } from '../brain/api'
import { useCallback, useEffect, useMemo, useRef, useState, type ReactNode } from 'react'
import { api, cardApi, extractWikilinks, request, semanticApi, statusOf, thisWindow, titleOf, type Card, type Exam, type Neighbor, type Note, type NoteSummary, type Tree } from '../api'
import RichEditor, { toDoc, type Doc } from '../editor/RichEditor'
import { Icon } from './Icons'
import SimilarNotes from './SimilarNotes'
import AddCard from './AddCard'
import MoreMenu from './MoreMenu'
import AiProblem from '../ai/Problem'
import Crumbs from './Crumbs'
import DayNav from './DayNav'
import { daysUntil, inDays, isDay } from './daily'
import { isTemplatePath, renderTemplate, templatesOf } from './templates'
import { t } from '../i18n'
import type { Editor as TiptapEditor, JSONContent } from '@tiptap/react'
import { chat, useAi } from '../ai/client'
import AiPanel, { type AiRequest } from '../ai/AiPanel'
import { cardAnswer, editSelection } from '../ai/prompts'
import { markdownToDoc, separateCards, withoutNewImages } from '../ai/edits'
import { showPassage, type Jump } from '../ask/jump'
import type { EditorAi } from '../editor/RichEditor'
import History from '../history/History'
import { historyApi, trashApi } from '../history/api'
import { updateEditor } from '../sync/updateEditor'
import Distill, { type Level } from '../brain/Distill'
import PublishDialog from '../publish/PublishDialog'

interface Props {
  noteId: number
  notes: NoteSummary[]
  tree: Tree
  exams: Exam[]
  onOpenDaily: (date: string) => void
  onOpenFolder: (path: string) => void
  onStudy: (path: string, name: string) => void
  onSaved: () => void
  onOpenLink: (title: string) => void
  onOpenNote: (id: number) => void
  onDelete: (id: number) => void
  onCreateSubpage: (title: string) => Promise<Note>
  onLocalGraph: () => void
  onExplain: () => void
  /** Opened from the sidebar with "Verlauf". */
  showHistory?: boolean
  onHistoryClosed: () => void
  onSettings: () => void
  /** Opened from a citation: the passage to show. */
  jump?: Jump
  onBackToAsk: () => void
  /** on a phone, where the top of the note is the only bar */
  onBack?: () => void
}

const SAVE_DELAY_MS = 500
/** A browser sends at most 64 KB along when a window is closed. */
const MAX_LAST_WORDS = 60_000

interface Unsaved { title: string; doc?: Doc; markdown?: string }
/** Notes that were left while they were being saved. Who opens one again waits for that, and goes on with what could not be saved. */
const leaving = new Map<number, { saved: Promise<void>; take: () => (Unsaved & { base: number }) | null }>()
const KIND_LABEL: Record<Card['kind'], string> = { basic: '→', reverse: '⇄', list: '☰', cloze: '▭', occlusion: '▣' }

export default function NotePage(props: Props) {
  const { noteId, notes, exams, onSaved, onOpenLink, onOpenNote, onDelete } = props
  const [title, setTitle] = useState('')
  const [doc, setDoc] = useState<Doc | null>(null)
  const [version, setVersion] = useState(0) // bump to reload the editor with new content
  const [text, setText] = useState('')
  const [status, setStatus] = useState<'saved' | 'dirty' | 'saving' | 'error'>('saved')
  const [backlinks, setBacklinks] = useState<NoteSummary[]>([])
  const [similar, setSimilar] = useState<Neighbor[]>([])
  const [unlike, setUnlike] = useState<Neighbor[]>([])
  const [cards, setCards] = useState<Card[]>([])
  const [source, setSource] = useState<string | null>(null) // raw Markdown mode
  const ai = useAi()
  const [aiOpen, setAiOpen] = useState(false)
  const [aiRequest, setAiRequest] = useState<AiRequest | null>(null)
  const [aiWorking, setAiWorking] = useState(false) // writing a card answer or rewriting a selection
  const [aiError, setAiError] = useState<string | null>(null)
  const [history, setHistory] = useState<{ current: Doc } | null>(null) // earlier versions are shown
  const phone = usePhone()
  const brain = useBrain()
  const [level, setLevel] = useState<Level>('all') // only marked passages or the summary are shown
  const [publishing, setPublishing] = useState(false)
  const [undo, setUndo] = useState(0) // version from before the last restore
  const [replaced, setReplaced] = useState(false) // another window wrote something that could not be merged
  const [deleted, setDeleted] = useState(false) // … or deleted the note
  const editorInstance = useRef<TiptapEditor | null>(null)
  const [editorObj, setEditorObj] = useState<TiptapEditor | null>(null)
  const pending = useRef<Unsaved | null>(null)
  const timer = useRef<ReturnType<typeof setTimeout>>(undefined)
  const savedAt = useRef(0)
  const saving = useRef(false)
  const inFlight = useRef<Promise<void>>(Promise.resolve()) // saves run one after another
  const latestDoc = useRef<Doc | null>(null) // what the editor shows right now
  const lastEdit = useRef(0)
  const notesRef = useRef(notes)
  notesRef.current = notes
  const propsRef = useRef(props)
  propsRef.current = props
  const jumped = useRef<Jump | null>(null)
  const titleRef = useRef<HTMLInputElement>(null)
  const focusTitle = useRef<boolean | null>(false) // null once done, so reloads don't steal focus

  const textTimer = useRef<ReturnType<typeof setTimeout>>(undefined)
  useEffect(() => () => clearTimeout(textTimer.current), [])

  const busy = () => !!pending.current || saving.current || Date.now() - lastEdit.current < 4000

  const load = useCallback(async (fetched?: Note, onlyIfIdle = false) => {
    const n = fetched ?? (await api.getNote(noteId))
    if (onlyIfIdle && busy()) return // the user started typing while we fetched
    const d = toDoc(n.content)
    latestDoc.current = d
    savedAt.current = n.updated_at
    if (focusTitle.current === false) focusTitle.current = n.title ? null : true // new note: start typing the title
    setTitle(n.title)
    setDoc(d)
    clearTimeout(textTimer.current)
    setText(docText(d))
    setVersion((v) => v + 1)
    api.backlinks(noteId).then(setBacklinks)
    cardApi.noteCards(noteId).then(setCards)
    semanticApi.similar(noteId).then(setSimilar).catch(() => setSimilar([]))
    semanticApi.unlike(noteId).then(setUnlike).catch(() => setUnlike([]))
  }, [noteId])

  useEffect(() => {
    let gone = false
    void (async () => {
      const left = leaving.get(noteId)
      await left?.saved
      const n = await api.getNote(noteId)
      if (gone) return
      const rest = left?.take()
      leaving.delete(noteId)
      if (!rest) return load(n)
      await load({ ...n, title: rest.title, content: rest.doc ? JSON.stringify(rest.doc) : n.content })
      if (rest.markdown !== undefined) setSource(rest.markdown)
      savedAt.current = rest.base
      pending.current = rest
      void flushRef.current()
    })()
    return () => {
      gone = true
    }
  }, [load, noteId])

  // Reload when the note changed elsewhere (Obsidian, MCP) and we have no local edits.
  // The list of notes tells when that may be so.
  const listed = notes.find((n) => n.id === noteId)?.updated_at
  useEffect(() => {
    const look = async () => {
      if (listed === savedAt.current || busy() || source !== null || document.hidden) return
      const n = await api.getNote(noteId).catch((e) => (statusOf(e) === 404 && setDeleted(true), null))
      if (n && n.updated_at !== savedAt.current) load(n, true)
    }
    const first = setTimeout(look, 300), t = setInterval(look, 3000)
    return () => {
      clearTimeout(first)
      clearInterval(t)
    }
  }, [noteId, load, source, listed])

  /** Something else changed the note while it was being edited: `saved` has both, the editor only what was `sent`. */
  const showMerged = useCallback((saved: Note, sent: { title: string; markdown?: string }) => {
    if (pending.current) {
      savedAt.current = saved.base ?? saved.updated_at // more was typed meanwhile; the next save brings it together
      return
    }
    setTitle((now) => (now === sent.title ? saved.title : now))
    if (sent.markdown !== undefined) {
      api.getMarkdown(noteId).then((r) => { if (!pending.current) setSource(r.markdown) }).catch(() => {})
      return
    }
    const d = toDoc(saved.content)
    if (!editorInstance.current || !updateEditor(editorInstance.current, d)) return void load(saved)
    latestDoc.current = d
    clearTimeout(textTimer.current)
    setText(docText(d))
  }, [noteId, load])

  const flush = useCallback((): Promise<void> => {
    clearTimeout(timer.current)
    const run = async () => {
      const p = pending.current
      if (!p) return
      pending.current = null
      setStatus('saving')
      saving.current = true
      try {
        const saved =
          p.markdown !== undefined
            ? await api.updateMarkdown(noteId, p.title, p.markdown, savedAt.current)
            : await api.updateNote(noteId, p.title, JSON.stringify(p.doc), savedAt.current)
        savedAt.current = saved.updated_at
        if (saved.merged) showMerged(saved, p)
        if (saved.replaced) setReplaced(true)
        setStatus(pending.current ? 'dirty' : 'saved')
        onSaved()
        cardApi.noteCards(noteId).then(setCards).catch(() => {})
        setTimeout(() => semanticApi.similar(noteId).then(setSimilar).catch(() => {}), 2500)
      } catch (e) {
        // Deleted elsewhere. What was typed is in the trash with it, unless it is gone from there, too (404).
        if ([404, 410].includes(statusOf(e))) {
          setDeleted(true)
          setStatus('saved')
          return
        }
        // keep the edit and try again; a newer edit made meanwhile wins
        pending.current ??= p
        setStatus('error')
        clearTimeout(timer.current)
        timer.current = setTimeout(() => void flushRef.current(), 4000)
      } finally {
        saving.current = false
      }
    }
    inFlight.current = inFlight.current.then(run, run)
    return inFlight.current
  }, [noteId, onSaved, showMerged])
  const flushRef = useRef(flush)
  flushRef.current = flush

  useEffect(() => () => {
    if (!pending.current && !saving.current) return
    leaving.set(noteId, {
      saved: flush(),
      take: () => {
        clearTimeout(timer.current)
        const rest = pending.current && { ...pending.current, base: savedAt.current }
        pending.current = null
        return rest
      },
    })
  }, [flush, noteId])

  // Opened from a citation: once per jump, after the blocks have been drawn.
  const [passageGone, setPassageGone] = useState(false)
  const { jump } = props
  useEffect(() => {
    if (!editorObj || !jump || jumped.current === jump) return
    const timer = setTimeout(() => {
      jumped.current = jump
      setPassageGone(!showPassage(editorObj, jump))
    }, 120)
    return () => clearTimeout(timer)
  }, [editorObj, jump])

  // Closing or reloading the tab within the save delay: send the last edit along.
  useEffect(() => {
    const lastWords = (p: Unsaved) => {
      const base = savedAt.current
      return new Blob([JSON.stringify(p.markdown !== undefined ? { title: p.title, markdown: p.markdown, base, editor: thisWindow } : { title: p.title, content: JSON.stringify(p.doc), base, editor: thisWindow })])
    }
    const onHide = () => {
      const p = pending.current
      if (!p) return
      pending.current = null
      const body = lastWords(p)
      fetch(`/api/notes/${noteId}`, { method: 'PUT', keepalive: body.size < MAX_LAST_WORDS, headers: { 'Content-Type': 'application/json' }, body }).catch(() => {})
    }
    // Too much for that: the browser asks whether to leave, and meanwhile it is saved.
    const onLeave = (e: BeforeUnloadEvent) => {
      const p = pending.current
      if (!p || lastWords(p).size < MAX_LAST_WORDS) return
      void flushRef.current()
      e.preventDefault()
    }
    // A phone closes apps in the background without another word.
    const onHidden = () => {
      if (document.visibilityState === 'hidden') void flushRef.current()
    }
    window.addEventListener('pagehide', onHide)
    window.addEventListener('beforeunload', onLeave)
    document.addEventListener('visibilitychange', onHidden)
    return () => {
      window.removeEventListener('pagehide', onHide)
      window.removeEventListener('beforeunload', onLeave)
      document.removeEventListener('visibilitychange', onHidden)
    }
  }, [noteId])

  const schedule = (next: Unsaved) => {
    pending.current = next
    setUndo(0)
    lastEdit.current = Date.now()
    setStatus('dirty')
    clearTimeout(timer.current)
    timer.current = setTimeout(flush, SAVE_DELAY_MS)
  }

  // What is shown around the text (links and so on) follows in a pause, so that no key has to wait for it.
  const typed = (next: string) => {
    clearTimeout(textTimer.current)
    if (!next.trim() !== !text.trim()) setText(next)
    else textTimer.current = setTimeout(() => setText(next), 300)
  }

  const toggleSource = async () => {
    await flush()
    if (source === null) {
      setSource((await api.getMarkdown(noteId)).markdown)
    } else {
      await load() // first, so the editor never mounts with the pre-Markdown document
      setSource(null)
    }
  }

  const openHistory = useCallback(async () => {
    await flushRef.current()
    const n = await api.getNote(noteId).catch(() => null)
    if (n) setHistory({ current: toDoc(n.content) })
  }, [noteId])
  const loaded = doc !== null
  useEffect(() => {
    if (props.showHistory && loaded) void openHistory()
  }, [props.showHistory, loaded, openHistory])

  const restored = async (version: number) => {
    setHistory(null)
    props.onHistoryClosed()
    await load()
    if (source !== null) setSource((await api.getMarkdown(noteId)).markdown)
    setUndo(version)
    onSaved()
  }

  const bringBack = async () => {
    await flush()
    const now = JSON.stringify(latestDoc.current)
    try {
      const { key } = await api.keepDeleted(noteId, title, source ?? now, source !== null)
      const { restored } = key ? await trashApi.restore([key]) : { restored: [(await request<Note>('/notes', { method: 'POST', body: JSON.stringify(source !== null ? { title, markdown: source } : { title, content: now }) })).id] }
      if (!restored.length) return setStatus('error')
      onSaved()
      onOpenNote(restored[0])
    } catch {
      setStatus('error')
    }
  }

  /**
   * Streams AI text into the editor at `at` (kept up to date while the user keeps typing)
   * and returns the final position range of what was written.
   */
  const streamInto = async (ed: TiptapEditor, start: number, req: Parameters<typeof chat>[0], oneLine: boolean) => {
    let at = start
    let written = ''
    const track = ({ transaction }: { transaction: import('@tiptap/pm/state').Transaction }) => {
      at = transaction.mapping.map(at, -1)
    }
    ed.on('transaction', track)
    try {
      const full = await chat(req, (text) => {
        const clean = text.replace(oneLine ? /\s*\n+\s*/g : /\n+/g, ' ').replace(/^\s+/, '')
        if (clean.length <= written.length || !clean.startsWith(written)) return
        ed.view.dispatch(ed.state.tr.insertText(clean.slice(written.length), at + written.length))
        written = clean
      })
      return { from: at, to: at + written.length, full }
    } finally {
      ed.off('transaction', track)
    }
  }

  const runAi = async (job: () => Promise<void>) => {
    if (aiWorking) return
    setAiWorking(true)
    setAiError(null)
    try {
      await flush()
      await job()
    } catch (e) {
      setAiError((e as Error).message)
    } finally {
      setAiWorking(false)
    }
  }

  const editorAi: EditorAi | null = ai
    ? {
        fillCard: (ed, card) =>
          runAi(async () => {
            const md = (await api.getMarkdown(noteId)).markdown
            let at = card.pos
            if (ed.state.doc.textBetween(at - 1, at) !== ' ') {
              ed.view.dispatch(ed.state.tr.insertText(' ', at))
              at += 1
            }
            await streamInto(ed, at, cardAnswer(titleOf(title), md, card.question, card.sep), true)
          }),
        explain: (text) => {
          if (!text.trim()) return
          setAiOpen(true)
          setAiRequest({ prompt: t('Erkläre mir die markierte Stelle verständlich, mit einem Beispiel.'), label: t('Erkläre die Markierung'), nonce: Date.now() })
        },
        rewrite: (ed, range, text, instruction) =>
          runAi(async () => {
            const md = (await api.getMarkdown(noteId)).markdown
            await historyApi.keep(noteId, 'ai').catch(() => {})
            const before = ed.getJSON()
            ed.view.dispatch(ed.state.tr.delete(range.from, range.to))
            const out = await streamInto(ed, range.from, editSelection(titleOf(title), md, text, instruction), false)
            // the streamed plain text becomes real blocks (lists, cards, math) once complete
            type Node = { type: string; content?: Node[] }
            const parsed = (withoutNewImages(await markdownToDoc(separateCards(out.full.trim())), before, instruction).content ?? []) as Node[]
            const single = parsed.length === 1 && parsed[0].type === 'paragraph'
            ed.chain().insertContentAt({ from: out.from, to: out.to }, single ? (parsed[0].content ?? []) : parsed).run()
          }),
      }
    : null

  const templates = useMemo(() => templatesOf(props.tree).filter((n) => n.id !== noteId), [props.tree, noteId])
  if (!doc) return <div className="scroll" />

  const links = extractWikilinks(text)
  const self = notes.find((n) => n.id === noteId)
  const folder = (self?.path ?? '').split('/').slice(0, -1).join('/')
  const inTemplates = isTemplatePath(props.tree, self?.path ?? '')
  const fromTemplate = async (id: number) => ((await renderTemplate(id, titleRef.current?.value.trim() ?? '')).content ?? []) as JSONContent[]
  // a new note: nothing in it but one empty line
  const blank = source === null && !text.trim() && ((latestDoc.current as JSONContent | null)?.content ?? []).every((n) => n.type === 'paragraph' && !n.content?.length)
  const startWith = async (id: number) => {
    const blocks = await fromTemplate(id).catch(() => null)
    const ed = editorInstance.current
    if (blocks?.length && ed && !docText(ed.getJSON()).trim()) ed.chain().focus().insertContentAt({ from: 0, to: ed.state.doc.content.size }, blocks).run()
  }

  return (
    <div className={`scroll ${ai && aiOpen && source === null ? 'with-ai' : ''}`}>
      {ai && aiOpen && source === null && (
        <AiPanel
          ai={ai}
          noteId={noteId}
          title={title}
          notes={notes}
          editor={editorObj}
          flush={flush}
          request={aiRequest}
          onClose={() => setAiOpen(false)}
          onOpenLink={(l) => flush().then(() => onOpenLink(l))}
        />
      )}
      <div className="note-top">
        {jump && (
          <button className="study-chip ask-back" aria-label={t('Zur Unterhaltung')} onClick={() => flush().then(props.onBackToAsk)}>
            <Icon name="back" /> <span>{t('Zur Unterhaltung')}</span>
          </button>
        )}
        {props.onBack ? (
          <>
            {!jump && <button className="icon-btn" aria-label={t('Zurück')} onClick={() => flush().then(props.onBack)}><Icon name="back" /></button>}
            <span className="spacer" />
          </>
        ) : (
          <Crumbs
            folder={folder}
            tree={props.tree}
            onFolder={(p) => flush().then(() => props.onOpenFolder(p))}
            onNote={(id) => flush().then(() => onOpenNote(id))}
          />
        )}
        {aiWorking && <span className="save-state ai-working">✦ {t('KI schreibt…')}</span>}
        <span className="save-state">{status === 'saved' ? '' : status === 'saving' ? t('Speichert…') : status === 'error' ? t('Nicht gespeichert – neuer Versuch…') : t('Bearbeitet')}</span>
        {editorObj && source === null && !inTemplates && level === 'all' && <AddCard editor={editorObj} />}
        {cards.length > 0 && self?.path && (
          <button className="study-chip" title={t('Karten dieser Notiz lernen')} onClick={() => flush().then(() => props.onStudy(self.path, titleOf(title)))}>
            <Icon name="cards" /> {t('Lernen')}
          </button>
        )}
        {ai && source === null && (
          <button className={`study-chip ai-chip ${aiOpen ? 'on' : ''}`} title={t('KI-Chat zu dieser Notiz: fragen, erklären lassen, ändern lassen')} onClick={() => setAiOpen((o) => !o)}>
            <Icon name="spark" /> {t('KI')}
          </button>
        )}
        <MoreMenu items={[
          text.trim().length > 40 && { icon: 'edit', label: t('Erklären'), title: t('Notiz verdecken und aus dem Kopf erklären'), run: () => flush().then(() => props.onExplain()) },
          phone && brain.on && level === 'all' && source === null && { icon: 'target', label: t('Nur das Wichtige zeigen'), run: () => setLevel('marked') },
          { icon: 'graph', label: t('Lokaler Graph'), run: props.onLocalGraph },
          { icon: 'share', label: t('Veröffentlichen'), run: () => flush().then(() => setPublishing(true)) },
          { icon: 'history', label: t('Verlauf'), run: openHistory },
          { icon: 'code', label: t('Markdown-Quelltext'), on: source !== null, run: toggleSource },
          {
            icon: 'trash', label: t('Notiz löschen'), danger: true, run: () => {
              if (!confirm(t('„{title}“ löschen?', { title: titleOf(title) }))) return
              clearTimeout(timer.current)
              pending.current = null // nothing left to save
              onDelete(noteId)
            },
          },
        ]} />
      </div>
      {aiError && <div className="note-ai-error"><AiProblem message={aiError} onClose={() => setAiError(null)} /></div>}
      {publishing && <PublishDialog noteId={noteId} notes={notes} onClose={() => setPublishing(false)} />}
      {history && (
        <History
          noteId={noteId}
          title={titleOf(title)}
          current={history.current}
          onClose={() => {
            setHistory(null)
            props.onHistoryClosed()
          }}
          onRestored={restored}
        />
      )}
      {undo > 0 && (
        <div className="hist-restored" role="status">
          {t('Frühere Fassung wiederhergestellt.')}
          <button className="btn small" onClick={() => historyApi.restore(noteId, undo).then(() => restored(0)).catch(() => setStatus('error'))}>{t('Rückgängig')}</button>
          <button className="icon-btn" title={t('Ausblenden')} onClick={() => setUndo(0)}><Icon name="x" /></button>
        </div>
      )}
      {deleted && (
        <div className="hist-restored" role="status">
          {t('Diese Notiz wurde gelöscht.')}
          <button className="btn small" onClick={() => void bringBack()}>{t('Wiederherstellen')}</button>
        </div>
      )}
      {replaced && !deleted && (
        <div className="hist-restored" role="status">
          {t('Die Notiz wurde auch woanders geändert, das steht im Verlauf.')}
          <button className="btn small" onClick={() => (setReplaced(false), void openHistory())}>{t('Verlauf')}</button>
          <button className="icon-btn" title={t('Ausblenden')} onClick={() => setReplaced(false)}><Icon name="x" /></button>
        </div>
      )}
      <div className="page note-page">
        {isDay(self?.title ?? '') && (
          <DayNav note={self!} notes={notes} onOpenNote={(id) => flush().then(() => onOpenNote(id))} onOpenDay={(d) => flush().then(() => props.onOpenDaily(d))} />
        )}
        <input
          ref={(el) => {
            titleRef.current = el
            if (el && focusTitle.current) {
              focusTitle.current = null
              el.focus()
            }
          }}
          className="title-input"
          aria-label={t('Titel')}
          onKeyDown={(e) => {
            // on into the text, as everywhere else
            if ((e.key !== 'Enter' && e.key !== 'ArrowDown') || e.nativeEvent.isComposing || !editorObj || source !== null) return
            e.preventDefault()
            // not commands.focus(): it waits a frame, and the next letter would still land in the title
            editorObj.commands.setTextSelection(1)
            editorObj.view.focus()
          }}
          value={title}
          placeholder={t('Ohne Titel')}
          onChange={(e) => {
            setTitle(e.target.value)
            schedule(source !== null ? { title: e.target.value, markdown: source } : { title: e.target.value, doc: pending.current?.doc ?? latestDoc.current ?? doc })
          }}
        />
        <div className="note-meta">
          {cards.length > 0 && (
            <span>
              <Icon name="cards" /> {cards.length === 1 ? t('1 Karte') : t('{n} Karten', { n: cards.length })}
            </span>
          )}
          {exams.map((e) => (
            <span key={e.id} className="exam-tag">
              <Icon name="calendar" /> {e.name}
              {daysUntil(e.date) >= 0 && ` · ${inDays(daysUntil(e.date))}`}
            </span>
          ))}
          {self?.path && source !== null && <span className="mono">{self.path}</span>}
        </div>

        {inTemplates && (
          <p className="template-note">
            <Icon name="note" />
            <span>{t('Das ist eine Vorlage. {{date}}, {{time}} und {{title}} werden beim Einfügen ersetzt. Karten in Vorlagen werden nicht gelernt.')}</span>
          </p>
        )}
        {blank && !inTemplates && templates.length > 0 && (
          <div className="template-chips">
            <span>{t('Mit Vorlage beginnen:')}</span>
            {templates.slice(0, 8).map((n) => <button key={n.id} className="btn small" onClick={() => startWith(n.id)}>{titleOf(n.title)}</button>)}
          </div>
        )}

        {passageGone && <p className="ask-gone">{t('Die zitierte Stelle steht so nicht mehr in dieser Notiz.')}</p>}
        {source === null && !inTemplates && (text.trim() !== '' || level !== 'all') && (
          <Distill
            level={level}
            onLevel={setLevel}
            doc={() => latestDoc.current}
            editor={editorObj}
            onJump={(p) => {
              setLevel('all')
              setTimeout(() => editorObj && !editorObj.isDestroyed && showPassage(editorObj, { text: p.block, anchor: p.block.slice(0, 60), heading: p.heading }), 60)
            }}
          />
        )}
        {source !== null ? (
          <textarea
            className="source-editor"
            aria-label={t('Markdown-Quelltext')}
            value={source}
            spellCheck={false}
            onChange={(e) => {
              setSource(e.target.value)
              schedule({ title, markdown: e.target.value })
            }}
          />
        ) : (
          <div className={level === 'all' ? undefined : 'distill-hidden'}><RichEditor
            key={version}
            initial={doc}
            getNotes={() => notesRef.current}
            getTitle={() => titleRef.current?.value ?? ''}
            onOpenLink={async (t) => {
              await flush()
              onOpenLink(t)
            }}
            onOpenNote={async (id) => {
              await flush()
              onOpenNote(id)
            }}
            templates={{
              getTemplates: () => templates.map((n) => ({ id: n.id, title: titleOf(n.title) })),
              renderTemplate: fromTemplate,
              setUpTemplates: () => void flush().then(props.onSettings),
            }}
            onCreateSubpage={(t) => propsRef.current.onCreateSubpage(t)}
            onReady={(ed) => {
              editorInstance.current = ed
              setEditorObj(ed)
            }}
            ai={editorAi}
            onChange={(d) => {
              latestDoc.current = d
              typed(docText(d))
              schedule({ title, doc: d })
            }}
          /></div>
        )}

        {source === null && (links.length > 0 || backlinks.length > 0 || similar.length > 0 || unlike.length > 0 || cards.length > 0) && (
          <div className="connections">
            {links.length > 0 && (
              <ConnSection id="links" title={t('Verlinkt')} count={links.length}>
                <div className="conn-list">
                  {links.map((l) => (
                    <button key={l} onClick={() => flush().then(() => onOpenLink(l))}>{l}</button>
                  ))}
                </div>
              </ConnSection>
            )}
            {backlinks.length > 0 && (
              <ConnSection id="backlinks" title={t('Erwähnt in')} count={backlinks.length}>
                <div className="conn-list">
                  {backlinks.map((b) => (
                    <button key={b.id} onClick={() => onOpenNote(b.id)}>{titleOf(b.title)}</button>
                  ))}
                </div>
              </ConnSection>
            )}
            {(similar.length > 0 || unlike.length > 0) && (
              <ConnSection id="similar" title={t('Ähnlich')} count={Math.min(similar.length, 6)}>
                <SimilarNotes
                  key={noteId} noteId={noteId} notes={similar.slice(0, 6)} hidden={unlike} onOpen={onOpenNote}
                  onChanged={() => Promise.all([semanticApi.similar(noteId).then(setSimilar), semanticApi.unlike(noteId).then(setUnlike)])}
                />
              </ConnSection>
            )}
            {cards.length > 0 && (
              <ConnSection id="cards" title={t('Karteikarten')} count={cards.length} closedByDefault>
                <div className="card-rows">
                  {cards.map((c) => (
                    <div key={c.id}>
                      <span className="kind">{KIND_LABEL[c.kind]}</span>
                      {c.front}
                    </div>
                  ))}
                </div>
              </ConnSection>
            )}
          </div>
        )}
      </div>
    </div>
  )
}

const CONN_KEY = 'synapse.connections'

/** Which sections below a note are open; remembered for all notes. */
function loadConnState(): Record<string, boolean> {
  try {
    return JSON.parse(localStorage.getItem(CONN_KEY) ?? '{}')
  } catch {
    return {}
  }
}

function ConnSection({ id, title, count, closedByDefault, children }: { id: string; title: string; count: number; closedByDefault?: boolean; children: ReactNode }) {
  const [open, setOpen] = useState(() => loadConnState()[id] ?? !closedByDefault)
  const toggle = () => {
    setOpen(!open)
    try {
      localStorage.setItem(CONN_KEY, JSON.stringify({ ...loadConnState(), [id]: !open }))
    } catch {
      /* private mode */
    }
  }
  return (
    <section className={open ? 'open' : ''}>
      <h2>
        <button className="conn-toggle" aria-expanded={open} onClick={toggle}>
          <Icon name="chevron" />
          {title}
          <span className="conn-count">{count}</span>
        </button>
      </h2>
      {open && children}
    </section>
  )
}

function docText(node: unknown): string {
  const n = node as { type?: string; text?: string; content?: unknown[]; attrs?: { title?: string } }
  if (n.type === 'text') return n.text ?? ''
  if (n.type === 'pageLink') return `[[${n.attrs?.title ?? ''}]]\n`
  const inner = (n.content ?? []).map(docText).join('')
  return n.type === 'paragraph' || n.type === 'heading' ? inner + '\n' : inner
}
