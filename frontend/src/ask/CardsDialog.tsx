import { useBack } from '../back'
import AiProblem from '../ai/Problem'
import { useEffect, useRef, useState } from 'react'
import { api, titleOf, type Tree } from '../api'
import { chat } from '../ai/client'
import { markdownToDoc, separateCards } from '../ai/edits'
import { Icon } from '../components/Icons'
import { toDoc } from '../editor/doc'
import { t } from '../i18n'
import { cardLines, cardsMarkdown, cardsRequest } from './answer'
import type { Passage } from './api'
import { useDialog } from '../components/useDialog'

interface Props {
  question: string
  answer: string
  passages: Passage[]
  cited: number[]
  tree: Tree
  onOpenNote: (id: number) => void
  onChanged: () => void
  onClose: () => void
}

/** Lets the AI write cards from an answer. The user sees and edits them before anything is saved. */
export default function CardsDialog({ question, answer, passages, cited, tree, onOpenNote, onChanged, onClose }: Props) {
  const [lines, setLines] = useState('')
  const [busy, setBusy] = useState(true)
  const [error, setError] = useState<string | null>(null)
  const [where, setWhere] = useState(0) // note id, 0 = a new note
  const started = useRef(false)

  // the notes the answer came from are the likely places
  const notes = [...new Set((cited.length ? cited.map((n) => passages[n - 1]) : passages).filter((p) => p.kind === 'note').map((p) => p.note_id!))]
    .map((id) => tree.notes.find((n) => n.id === id))
    .filter((n) => !!n)

  useEffect(() => {
    if (started.current) return // StrictMode runs effects twice, the request costs money
    started.current = true
    chat(cardsRequest(question, answer || passages.map((p) => p.text).join('\n\n'), passages, cited), (text) => setLines(cardLines(text, passages.length)))
      .then((text) => {
        const found = cardLines(text, passages.length)
        setLines(found)
        if (!found) setError(t('Die KI hat keine Karten geschrieben. Du kannst selbst welche eintragen.'))
      })
      .catch((e) => setError((e as Error).message))
      .finally(() => setBusy(false))
  }, [question, answer, passages, cited])

  const dialogBox = useDialog()
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [onClose])

  const save = async () => {
    setBusy(true)
    setError(null)
    try {
      const markdown = separateCards(cardsMarkdown(lines, passages))
      let id = where
      if (id) {
        // added at the end of the note's document, everything above stays as it is
        const note = await api.getNote(id)
        const doc = toDoc(note.content) as { content?: unknown[] }
        const added = (await markdownToDoc(`## ${t('Karteikarten')}\n\n${markdown}`)) as { content?: unknown[] }
        await api.updateNote(id, note.title, JSON.stringify({ ...doc, content: [...(doc.content ?? []), ...(added.content ?? [])] }))
      } else {
        const title = `${t('Karteikarten')} – ${question.replace(/\s+/g, ' ').slice(0, 80)}`
        id = (await api.createNote(title, JSON.stringify(await markdownToDoc(markdown)))).id
      }
      onChanged()
      onOpenNote(id)
    } catch (e) {
      setError((e as Error).message)
      setBusy(false)
    }
  }

  useBack(onClose)
  const count = lines.split('\n').filter((l) => l.trim()).length
  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div className="modal ask-cards" ref={dialogBox} role="dialog" aria-modal="true" aria-label={t('Karten daraus machen')}>
        <header>
          <h2>{t('Karten daraus machen')}</h2>
          <button className="icon-btn" onClick={onClose} aria-label={t('Schließen')}><Icon name="x" /></button>
        </header>
        <p className="muted">{t('Eine Karte pro Zeile: Frage >> Antwort. Du kannst sie ändern oder Zeilen löschen. Die Zahl am Ende ist die Quelle.')}</p>
        <textarea className="text-input" rows={9} value={lines} readOnly={busy} autoFocus aria-label={t('Karten')} placeholder={busy ? t('KI schreibt…') : ''} onChange={(e) => setLines(e.target.value)} />
        <label className="field">
          {t('Speichern in')}
          <select className="text-input" value={where} onChange={(e) => setWhere(Number(e.target.value))}>
            <option value={0}>{t('Neue Notiz')}</option>
            {notes.map((n) => <option key={n.id} value={n.id}>{titleOf(n.title)}</option>)}
          </select>
        </label>
        {error && <AiProblem message={error} />}
        <footer>
          <button className="btn" onClick={onClose}>{t('Abbrechen')}</button>
          <button className="btn primary" disabled={busy || !count} onClick={save}>{busy ? t('Einen Moment…') : count === 1 ? t('1 Karte speichern') : t('{n} Karten speichern', { n: count })}</button>
        </footer>
      </div>
    </div>
  )
}
