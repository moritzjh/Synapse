import { useBack } from '../back'
import { useEffect, useRef, useState } from 'react'
import { Selection } from '@tiptap/pm/state'
import type { Editor, JSONContent } from '@tiptap/react'
import { Icon } from './Icons'
import { t } from '../i18n'

/** Signs that make a card must not appear inside of a question or an answer. */
const literal = (s: string) => s.trim().replace(/(^|\s)>>(?=\s|$)/g, '$1»').replace(/(^|\s)::(?=\s|$)/g, '$1∷').replace(/\{\{/g, '{ {')
const lines = (s: string): JSONContent[] => literal(s).split('\n').flatMap((l, i) => [...(i ? [{ type: 'hardBreak' }] : []), ...(l ? [{ type: 'text', text: l }] : [])])

/** Below the paragraph with the cursor, or in its place if it is empty; at the end if nobody has put a cursor anywhere. */
function insert(editor: Editor, question: string, answer: string, both: boolean, atCursor: boolean) {
  const { doc, selection } = editor.state
  const $from = selection.$from
  const index = atCursor && $from.depth ? $from.index(0) : doc.childCount - 1
  let at = 0
  for (let i = 0; i < index; i++) at += doc.child(i).nodeSize
  const block = doc.child(index)
  const blank = block.type.name === 'paragraph' && !block.content.size
  // a card without an answer of its own takes the list below it, so do not get between the two
  const from = blank ? at : at + block.nodeSize
  const card = { type: 'paragraph', content: [...lines(question), { type: 'text', text: both ? ' :: ' : ' >> ' }, ...lines(answer)] }
  editor
    .chain()
    .insertContentAt(blank ? { from, to: from + block.nodeSize } : from, card)
    .command(({ tr }) => {
      const node = tr.doc.nodeAt(from)
      if (node) tr.setSelection(Selection.near(tr.doc.resolve(from + node.nodeSize - 1), -1)).scrollIntoView()
      return true
    })
    .run()
}

/** Button and small form for a flashcard, for everybody who does not know "question >> answer" yet. */
export default function AddCard({ editor }: { editor: Editor }) {
  const [open, setOpen] = useState(false)
  const [question, setQuestion] = useState('')
  const [answer, setAnswer] = useState('')
  const [both, setBoth] = useState(false)
  const [added, setAdded] = useState(0)
  const first = useRef<HTMLTextAreaElement>(null)
  const box = useRef<HTMLDivElement>(null)
  const placed = useRef(false) // there is a cursor in the note
  useEffect(() => {
    const focus = () => void (placed.current = true)
    editor.on('focus', focus)
    return () => void editor.off('focus', focus)
  }, [editor])

  useEffect(() => void (open && first.current?.focus()), [open])
  useEffect(() => {
    const dom = editor.view.dom
    const show = () => setTimeout(() => setOpen(true)) // not before the tap is over, that would close it again
    dom.addEventListener('add-card', show) // from the bar above the keyboard, see TypeBar.tsx
    return () => dom.removeEventListener('add-card', show)
  }, [editor])

  useEffect(() => {
    if (!open) return
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Escape') return
      setOpen(false)
      box.current?.querySelector('button')?.focus()
    }
    // what is half written stays when clicking somewhere else
    const out = (e: MouseEvent) => !box.current?.contains(e.target as Node) && !question && !answer && setOpen(false)
    document.addEventListener('keydown', key)
    document.addEventListener('mousedown', out)
    return () => {
      document.removeEventListener('keydown', key)
      document.removeEventListener('mousedown', out)
    }
  }, [open, question, answer])

  useBack(() => setOpen(false), open)

  const toggle = () => {
    if (!open) {
      const { from, to } = editor.state.selection
      const marked = editor.state.doc.textBetween(from, to, '\n').trim()
      if (marked && marked.length < 300) setQuestion(marked)
      setAdded(0)
    }
    setOpen(!open)
  }
  const add = () => {
    if (!question.trim() || !answer.trim()) return
    insert(editor, question, answer, both, placed.current)
    placed.current = true
    setQuestion('')
    setAnswer('')
    setAdded(added + 1)
    first.current?.focus()
  }
  const send = (e: React.KeyboardEvent) => {
    if (e.key !== 'Enter' || !(e.ctrlKey || e.metaKey)) return
    e.preventDefault()
    add()
  }

  return (
    <div className="add-card" ref={box}>
      <button className={`study-chip ${open ? 'on' : ''}`} aria-expanded={open} title={t('Karteikarte hinzufügen')} onClick={toggle}>
        <Icon name="plus" /> <span className="long">{t('Karteikarte')}</span><span className="short">{t('Karte')}</span>
      </button>
      {open && <div className="more-scrim" onClick={() => setOpen(false)} />}
      {open && (
        <form
          className="add-card-form"
          onSubmit={(e) => {
            e.preventDefault()
            add()
          }}
        >
          <label className="field">
            {t('Frage')}
            <textarea ref={first} className="text-input" rows={2} value={question} onChange={(e) => setQuestion(e.target.value)} onKeyDown={send} />
          </label>
          <label className="field">
            {t('Antwort')}
            <textarea className="text-input" rows={3} value={answer} onChange={(e) => setAnswer(e.target.value)} onKeyDown={send} />
          </label>
          <label className="check"><input type="checkbox" checked={both} onChange={(e) => setBoth(e.target.checked)} /> {t('Auch umgekehrt abfragen')}</label>
          <div className="add-card-foot">
            <button type="submit" className="btn primary" disabled={!question.trim() || !answer.trim()}>{t('Hinzufügen')}</button>
            <span className="muted" role="status">{added > 0 ? (added === 1 ? t('1 Karte steht in der Notiz') : t('{n} Karten stehen in der Notiz', { n: added })) : ''}</span>
          </div>
          <p className="muted small not-phone">{t('Schneller beim Schreiben:')} <code>{t('Frage >> Antwort')}</code></p>
        </form>
      )}
    </div>
  )
}
