import { useEffect, useRef, useState } from 'react'
import { EditorContent, useEditor, useEditorState, type Editor } from '@tiptap/react'
import { BubbleMenu } from '@tiptap/react/menus'
import { NodeSelection } from '@tiptap/pm/state'
import StarterKit from '@tiptap/starter-kit'
import { TableKit } from '@tiptap/extension-table'
import Highlight from '@tiptap/extension-highlight'
import { TaskItem, TaskList } from '@tiptap/extension-list'
import { Placeholder } from '@tiptap/extensions'
import { Details, DetailsContent, DetailsSummary } from '@tiptap/extension-details'
import { Mermaid } from './Mermaid'
import { OcclusionImage } from './OcclusionImage'
import { Callout, PageLink } from './blocks'
import { Database } from './database/Database'
import type { NoteSummary } from '../api'
import { SyntaxHighlight } from './syntax'
import { SlashCommands, WikilinkSuggest, type SlashOptions } from './commands'
import { insertImages } from './upload'
import { CodeBlock } from './CodeBlock'
import { BlockBackspace, CardTyping, CaretMargin } from './typing'
import { BlockFormula, InlineFormula, closeMathEditor, editMath, katexOptions } from './Math'
import { BlockHandle, TARGETS, applyTarget, type Target } from './BlockHandle'
import type { Doc } from './doc'
import { AiCardFill, type CardToFill } from './aiCard'
import { SourceHit } from '../ask/jump'
import TypeBar from './TypeBar'
import { isTouch, useTouch } from '../useMedia'
import { useBrain } from '../brain/api'
import { t } from '../i18n'

// translated placeholders for empty list items and quotes (see index.css)
document.documentElement.style.setProperty('--ph-list', JSON.stringify(t('Liste')))
document.documentElement.style.setProperty('--ph-quote', JSON.stringify(t('Zitat')))

export { toDoc } from './doc'
export type { Doc } from './doc'

interface Props {
  initial: Doc
  onChange: (doc: Doc) => void
  onOpenLink: (title: string) => void
  onOpenNote: (id: number) => void
  onCreateSubpage: (title: string) => Promise<{ id: number; title: string }>
  getNotes: () => NoteSummary[]
  templates: Omit<SlashOptions, 'createSubpage'>
  getTitle?: () => string
  /** Gives the page access to the editor (AI answers are inserted through it). */
  onReady?: (editor: Editor | null) => void
  /** Only for looking at (earlier versions). */
  readOnly?: boolean
  /** Set only when an AI is configured: adds the AI buttons. */
  ai?: EditorAi | null
}

export interface EditorAi {
  /** write the answer of an unanswered "Question >>" line */
  fillCard: (editor: Editor, card: CardToFill) => void
  /** explain the selected text in the AI panel */
  explain: (text: string) => void
  /** rewrite the selection following an instruction, live in place */
  rewrite: (editor: Editor, range: { from: number; to: number }, text: string, instruction: string) => void
}

export default function RichEditor(props: Props) {
  // Extensions are created once; route callbacks through a ref so they stay current.
  const cb = useRef(props)
  cb.current = props
  const editorRef = useRef<Editor | null>(null) // declared first: extensions read it while the editor is created

  const editor = useEditor({
    extensions: [
      StarterKit.configure({ codeBlock: false, link: { openOnClick: false, autolink: true } }),
      TableKit.configure({ table: { resizable: true } }),
      OcclusionImage.configure({ allowBase64: false }),
      Highlight,
      TaskList,
      TaskItem.configure({ nested: true, a11y: { checkboxLabel: (node) => node.textContent || t('Aufgabe') } }),
      CodeBlock,
      CardTyping,
      CaretMargin,
      BlockBackspace,
      BlockHandle,
      SourceHit,
      InlineFormula.configure({ katexOptions, onClick: (_n, pos) => editorRef.current?.isEditable && editMath(editorRef.current, pos, false) }),
      BlockFormula.configure({
        katexOptions: { ...katexOptions, displayMode: true },
        onClick: (_n, pos) => editorRef.current?.isEditable && editMath(editorRef.current, pos, true),
      }),
      Mermaid,
      Callout,
      Details.configure({ persist: true, HTMLAttributes: { class: 'toggle' } }),
      DetailsSummary,
      DetailsContent,
      Database,
      PageLink.configure({ getNotes: () => cb.current.getNotes(), onOpenNote: (id) => cb.current.onOpenNote(id) }),
      Placeholder.configure({
        includeChildren: true,
        // Only the node itself is looked at here: this runs while a transaction is applied, when
        // editor.state is still the previous document. List and quote placeholders come from CSS.
        placeholder: ({ node }) => {
          if (node.type.name === 'heading') return t('Überschrift {level}', { level: node.attrs.level })
          if (node.type.name === 'detailsSummary') return t('Titel')
          return t('Schreibe, oder tippe / für Blöcke')
        },
      }),
      SyntaxHighlight.configure({
        onOpenLink: (t) => cb.current.onOpenLink(t),
        getNotes: () => cb.current.getNotes(),
        getSelfTitle: () => cb.current.getTitle?.() ?? '',
      }),
      AiCardFill.configure({
        onFill: () => {
          const ai = cb.current.ai
          return ai && editorRef.current ? (card) => ai.fillCard(editorRef.current!, card) : null
        },
      }),
      SlashCommands.configure({
        createSubpage: (t) => cb.current.onCreateSubpage(t),
        getTemplates: () => cb.current.templates.getTemplates(),
        renderTemplate: (id) => cb.current.templates.renderTemplate(id),
        setUpTemplates: () => cb.current.templates.setUpTemplates(),
      }),
      WikilinkSuggest.configure({ getTitles: () => cb.current.getNotes().map((n) => n.title) }),
    ],
    content: props.initial,
    editable: !props.readOnly,
    editorProps: {
      attributes: { 'aria-label': t('Text der Notiz'), 'aria-multiline': 'true', role: 'textbox' },
      handleKeyDown: (view, event) => {
        // Alt+F10 goes to the toolbar of what is selected, as in other editors; Escape comes back.
        if (event.key !== 'F10' || !event.altKey) return false
        const first = view.dom.parentElement?.querySelector<HTMLElement>('.bubble button') ?? document.querySelector<HTMLElement>('.bubble button')
        first?.focus()
        return !!first
      },
      handlePaste: (_view, event) => {
        const files = [...(event.clipboardData?.files ?? [])].filter((f) => f.type.startsWith('image/'))
        if (!files.length || !editorRef.current) return false
        insertImages(editorRef.current, files)
        return true
      },
      handleDrop: (view, event) => {
        const files = [...(event.dataTransfer?.files ?? [])].filter((f) => f.type.startsWith('image/'))
        if (!files.length || !editorRef.current) return false
        const pos = view.posAtCoords({ left: event.clientX, top: event.clientY })?.pos
        insertImages(editorRef.current, files, pos)
        return true
      },
    },
    onUpdate: ({ editor }) => cb.current.onChange(editor.getJSON() as Doc),
    onDestroy: () => closeMathEditor(),
  })
  editorRef.current = editor
  useEffect(() => {
    cb.current.onReady?.(editor)
    return () => cb.current.onReady?.(null)
  }, [editor])

  const touch = useTouch()
  if (!editor) return null
  if (props.readOnly) return <EditorContent editor={editor} />
  return (
    <>
      <FormatMenu editor={editor} ai={props.ai ?? null} />
      <TableMenu editor={editor} />
      {touch && <TypeBar editor={editor} />}
      <EditorContent editor={editor} />
    </>
  )
}

/** Appears above selected text – the only formatting chrome in the UI. */
function FormatMenu({ editor, ai }: { editor: Editor; ai: EditorAi | null }) {
  const brain = useBrain()
  const [typeOpen, setTypeOpen] = useState(false)
  const [asking, setAsking] = useState(false) // the "Change…" instruction field is open
  const [instruction, setInstruction] = useState('')
  const selected = () => {
    const { from, to } = editor.state.selection
    return { from, to, text: editor.state.doc.textBetween(from, to, '\n') }
  }
  const rewrite = (how: string) => {
    if (!ai || !how.trim()) return
    const { from, to, text } = selected()
    ai.rewrite(editor, { from, to }, text, how.trim())
    setAsking(false)
    setInstruction('')
  }
  const s = useEditorState({
    editor,
    selector: ({ editor: e }) => ({
      bold: e.isActive('bold'),
      italic: e.isActive('italic'),
      underline: e.isActive('underline'),
      strike: e.isActive('strike'),
      code: e.isActive('code'),
      highlight: e.isActive('highlight'),
      type: (e.isActive('heading', { level: 1 })
        ? 'h1'
        : e.isActive('heading', { level: 2 })
          ? 'h2'
          : e.isActive('heading', { level: 3 })
            ? 'h3'
            : e.isActive('taskList')
              ? 'task'
              : e.isActive('orderedList')
                ? 'ordered'
                : e.isActive('bulletList')
                  ? 'bullet'
                  : e.isActive('blockquote')
                    ? 'quote'
                    : e.isActive('callout')
                      ? 'callout'
                      : 'text') as Target,
    }),
  })
  const c = () => editor.chain().focus()
  const cloze = () => {
    const { from, to } = editor.state.selection
    c().insertContentAt({ from, to }, `{{${editor.state.doc.textBetween(from, to)}}}`).run()
  }
  // "Frage Antwort" with "Antwort" selected → "Frage >> Antwort"
  const toCard = () => {
    const { from, to, $from } = editor.state.selection
    const start = $from.start()
    const before = editor.state.doc.textBetween(start, from)
    if (/ (>>|::) /.test(editor.state.doc.textBetween(start, $from.end()))) return
    if (before.trim()) c().insertContentAt({ from: from, to: from }, before.endsWith(' ') ? '>> ' : ' >> ').run()
    else c().insertContentAt({ from: to, to }, ' >> ').run()
  }
  const link = () => {
    const prev = editor.getAttributes('link').href as string | undefined
    const href = prompt(t('Link-Adresse'), prev ?? 'https://')
    if (href === null) return
    if (!href) c().unsetLink().run()
    else c().extendMarkRange('link').setLink({ href }).run()
  }
  return (
    <BubbleMenu
      editor={editor}
      pluginKey="formatMenu"
      // starts where the selection starts (like Notion) and stays inside the window instead of
      // sliding under the sidebar when the selection is short or near the left edge
      // Above it a phone or tablet shows its own menu for the selection.
      options={{ placement: isTouch() ? 'bottom-start' : 'top-start', offset: isTouch() ? 22 : 8, shift: { padding: 12 }, flip: { padding: 12 }, onHide: () => { setAsking(false); setTypeOpen(false) } }}
      shouldShow={({ editor: e, from, to }) =>
        from !== to &&
        !(e.state.selection instanceof NodeSelection) && // a whole block picked via the handle
        !e.isActive('codeBlock') &&
        !e.isActive('image') &&
        !e.isActive('mermaid')
      }
    >
      <Toolbar editor={editor} label={t('Text formatieren')}>
        <Btn on={s.bold} title={t('Fett (Strg+B)')} run={() => c().toggleBold().run()}><b>B</b></Btn>
        <Btn on={s.italic} title={t('Kursiv (Strg+I)')} run={() => c().toggleItalic().run()}><i>I</i></Btn>
        <Btn on={s.underline} title={t('Unterstrichen (Strg+U)')} run={() => c().toggleUnderline().run()}><u>U</u></Btn>
        <Btn on={s.strike} title={t('Durchgestrichen')} run={() => c().toggleStrike().run()}><s>S</s></Btn>
        <Btn on={s.code} title="Code" run={() => c().toggleCode().run()}>{'<>'}</Btn>
        <Btn on={s.highlight} title={t('Markieren')} run={() => c().toggleHighlight().run()}><span className="hl">M</span></Btn>
        {brain.on && <Btn on={s.highlight && s.bold} title={t('Als eine der wichtigsten Stellen markieren')} run={() => (s.highlight && s.bold ? c().unsetBold().run() : c().setHighlight().setBold().run())}><span className="hl">★</span></Btn>}
        <Btn title="Link" run={link}>↗</Btn>
        <span className="sep" />
        <span className="bubble-type">
          <Btn title={t('Block umwandeln')} run={() => setTypeOpen((o) => !o)}>
            {TARGETS.find((x) => x.id === s.type)?.label ?? t('Text')} ▾
          </Btn>
          {typeOpen && (
            <span className="bubble-type-list">
              {TARGETS.map((x) => (
                <Btn key={x.id} on={x.id === s.type} title={x.label} run={() => { applyTarget(c(), x.id).run(); setTypeOpen(false) }}>
                  <span className="bm-icon">{x.icon}</span>{x.label}
                </Btn>
              ))}
            </span>
          )}
        </span>
        <span className="sep" />
        <span className="bubble-cards">
          <Btn title={t('Als Lücke abdecken {{ }}')} run={cloze}>{t('Lücke')}</Btn>
          <Btn title={t('Zeile zur Karteikarte machen: Auswahl wird zur Antwort')} run={toCard}>{t('Karte')}</Btn>
        </span>
        {ai && (
          <>
            <span className="sep" />
            <Btn title={t('Markierten Text von der KI erklären lassen')} run={() => { ai.explain(selected().text); editor.view.dispatch(editor.state.tr.setMeta('formatMenu', 'hide')) }}>
              <span className="ai-spark">✦</span> {t('Erklären')}
            </Btn>
            <Btn on={asking} title={t('Markierten Text von der KI ändern lassen')} run={() => setAsking((a) => !a)}>
              {t('Ändern…')}
            </Btn>
          </>
        )}
        {ai && asking && (
          <div className="bubble-ask">
            <input
              autoFocus
              value={instruction}
              aria-label={t('Was soll die KI ändern? z. B. kürzer, als Liste')}
              placeholder={t('Was soll die KI ändern? z. B. kürzer, als Liste')}
              onChange={(e) => setInstruction(e.target.value)}
              onKeyDown={(e) => {
                if (e.key === 'Enter') {
                  e.preventDefault()
                  rewrite(instruction)
                }
                if (e.key === 'Escape') setAsking(false)
              }}
            />
            {[t('Kürzer'), t('Einfacher'), t('Als Liste'), t('Karteikarten daraus')].map((p) => (
              <Btn key={p} title={p} run={() => rewrite(p)}>{p}</Btn>
            ))}
          </div>
        )}
      </Toolbar>
    </BubbleMenu>
  )
}

function TableMenu({ editor }: { editor: Editor }) {
  const c = () => editor.chain().focus()
  return (
    <BubbleMenu
      editor={editor}
      pluginKey="tableMenu"
      options={{ placement: 'top-start' }}
      shouldShow={({ editor: e, from, to }) => e.isActive('table') && from === to}
    >
      <Toolbar editor={editor} label={t('Tabelle')}>
        <Btn title={t('Zeile darunter')} run={() => c().addRowAfter().run()}>{t('+ Zeile')}</Btn>
        <Btn title={t('Spalte rechts')} run={() => c().addColumnAfter().run()}>{t('+ Spalte')}</Btn>
        <span className="sep" />
        <Btn title={t('Zeile löschen')} run={() => c().deleteRow().run()}>{t('− Zeile')}</Btn>
        <Btn title={t('Spalte löschen')} run={() => c().deleteColumn().run()}>{t('− Spalte')}</Btn>
        <span className="sep" />
        <Btn title={t('Tabelle löschen')} run={() => c().deleteTable().run()}>{t('Löschen')}</Btn>
      </Toolbar>
    </BubbleMenu>
  )
}

/** Left and right move between the buttons, Escape goes back to the text. */
function Toolbar({ editor, label, children }: { editor: Editor; label: string; children: React.ReactNode }) {
  return (
    <div
      className="bubble" role="toolbar" aria-label={label}
      onKeyDown={(e) => {
        const all = [...e.currentTarget.querySelectorAll('button')]
        const at = all.indexOf(e.target as HTMLButtonElement)
        const step = e.key === 'ArrowRight' || e.key === 'ArrowDown' ? 1 : e.key === 'ArrowLeft' || e.key === 'ArrowUp' ? -1 : 0
        if (step && at >= 0) all[(at + step + all.length) % all.length].focus()
        else if (e.key === 'Escape') editor.commands.focus()
        else return
        e.preventDefault()
      }}
    >
      {children}
    </div>
  )
}

function Btn(p: { on?: boolean; title: string; run: () => void; children: React.ReactNode }) {
  return (
    <button
      className={p.on ? 'on' : ''}
      type="button"
      title={p.title}
      aria-pressed={p.on}
      // on pressing, so the text keeps the focus and what is selected
      onMouseDown={(e) => {
        e.preventDefault()
        p.run()
      }}
      onClick={(e) => e.detail === 0 && p.run()} // Enter and space
    >
      {p.children}
    </button>
  )
}
