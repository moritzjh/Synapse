import { usePhone } from '../useMedia'
import { useBack } from '../back'
import { useState } from 'react'
import type { Editor } from '@tiptap/react'
import { TextSelection } from '@tiptap/pm/state'
import type { Doc } from '../editor/doc'
import { t } from '../i18n'
import { useBrain } from './api'
import { passages, summaryOf, type Passage } from './levels'

export type Level = 'all' | 'marked' | 'best' | 'summary'
const LEVELS: [Level, string][] = [['all', t('Alles')], ['marked', t('Markiert')], ['best', t('Das Wichtigste')], ['summary', t('Kurzfassung')]]

interface Props {
  level: Level
  onLevel: (l: Level) => void
  /** what the editor shows right now */
  doc: () => Doc | null
  editor: Editor | null
  onJump: (p: Passage) => void
}

/** Shows only the marked passages of a note, only the most important, or only the short summary. */
export default function Distill({ level, onLevel, doc, editor, onJump }: Props) {
  const { on } = useBrain()
  const [help, setHelp] = useState(false)
  const phone = usePhone()
  useBack(() => onLevel('all'), level !== 'all')
  if (!on || (phone && level === 'all')) return null // on a phone it is in the menu of the note
  const now = level === 'all' ? null : doc()
  const summary = now && level === 'summary' ? summaryOf(now) : null
  const list = !now ? [] : level === 'summary' ? (summary ? [] : (passages(now, true).length ? passages(now, true) : passages(now, false))) : passages(now, level === 'best')

  /** The cursor goes into the summary, which is created at the top if there is none yet. */
  const writeSummary = () => {
    if (!editor) return
    onLevel('all')
    // after the editor is visible again
    setTimeout(() => {
      if (editor.isDestroyed) return
      let at = -1
      editor.state.doc.forEach((n, pos) => {
        if (at < 0 && n.type.name === 'callout' && n.attrs.kind === 'summary') at = pos + n.nodeSize - 2
      })
      if (at < 0) {
        editor.commands.insertContentAt(0, { type: 'callout', attrs: { kind: 'summary' }, content: [{ type: 'paragraph' }] })
        at = 2
      }
      editor.view.dispatch(editor.state.tr.setSelection(TextSelection.near(editor.state.doc.resolve(at), -1)).scrollIntoView())
      editor.view.focus()
    }, 0)
  }

  return (
    <div className="distill">
      <div className="distill-bar">
        <div className="seg" role="group" aria-label={t('Wie viel der Notiz gezeigt wird')}>
          {LEVELS.map(([l, name]) => <button key={l} className={l === level ? 'on' : ''} aria-pressed={l === level} onClick={() => onLevel(l)}>{name}</button>)}
        </div>
        <button className="icon-btn" title={t('Wie geht das?')} aria-label={t('Wie geht das?')} aria-expanded={help} onClick={() => setHelp((h) => !h)}>?</button>
      </div>
      {help && (
        <ol className="distill-help">
          <li>{t('Markiere beim Lesen die Stellen, die du behalten willst (Text auswählen, dann M).')}</li>
          <li>{t('Wähle beim nächsten Lesen aus den markierten Stellen die besten (Text auswählen, dann ★).')}</li>
          <li>{t('Schreibe am Ende eine Kurzfassung in eigenen Worten.')}</li>
        </ol>
      )}
      {now && (
        <div className="distill-view">
          {level === 'summary' && summary && (
            <>
              {summary.split('\n').map((p, i) => <p key={i}>{p}</p>)}
              <button className="btn small" onClick={writeSummary}>{t('Bearbeiten')}</button>
            </>
          )}
          {level === 'summary' && !summary && (
            <div className="distill-empty">
              <p>{t('Schreibe in ein paar Sätzen, was du in einem Jahr noch wissen willst.')}</p>
              <button className="btn" onClick={writeSummary}>{t('Kurzfassung schreiben')}</button>
            </div>
          )}
          {level === 'marked' && !list.length && <p className="distill-empty">{t('Noch nichts markiert: Text auswählen, dann auf M tippen.')}</p>}
          {level === 'best' && !list.length && <p className="distill-empty">{t('Noch nichts ausgewählt: Text auswählen, dann auf ★ tippen.')}</p>}
          {level === 'summary' && list.length > 0 && <h4>{t('Deine markierten Stellen')}</h4>}
          {list.map((p, i) =>
            p.kind === 'heading' ? <h3 key={i}>{p.parts.join(' … ')}</h3> : (
              <button key={i} title={t('Stelle in der Notiz zeigen')} onClick={() => onJump(p)}>{p.parts.join(' … ')}</button>
            ),
          )}
        </div>
      )}
    </div>
  )
}
