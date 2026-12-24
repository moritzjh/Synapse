import { memo, useEffect, useRef, useState, type CSSProperties } from 'react'
import { titleOf, type NoteSummary } from '../api'
import Markdown from '../ai/Markdown'
import { Icon, type IconName } from '../components/Icons'
import { baseOf } from '../components/tree'
import { t } from '../i18n'
import { safeHref } from '../publish/render'
import { vaultFile } from './api'
import { colorOf, SIDES, type CardNode } from './model'
import { cardName, isCanvas, isImage, isPdf } from './names'
import { notePreview, pdfPreview, textPreview } from './preview'

interface Props {
  card: CardNode
  /** the note a file card shows, if there is one */
  note?: NoteSummary
  selected: boolean
  /** show the points for new arrows */
  alone: boolean
  editing: boolean
  /** zoomed out so far that text cannot be read */
  small: boolean
  onEdited: (value: string) => void
}

/** One card. All pointer actions are handled by the page, which finds the card by its data attributes. */
export default memo(function CardView({ card, note, selected, alone, editing, small, onEdited }: Props) {
  const color = colorOf(card.color)
  const style = { left: card.x, top: card.y, width: card.width, height: card.height, '--cv-c': color, '--cv-most': Math.max(1, Math.min(card.width, card.height) / 60) } as CSSProperties
  const group = card.type === 'group'
  return (
    <div
      className={`cv-card cv-${group ? 'group' : 'box'} ${color ? 'colored' : ''} ${selected ? 'on' : ''} ${small ? 'small' : ''}`}
      style={style}
      data-card={card.id}
      id={`cv-${card.id}`}
      role="option"
      aria-selected={selected}
      aria-label={cardName(card, note)}
    >
      {group ? <GroupLabel card={card} editing={editing} onEdited={onEdited} /> : <Content card={card} note={note} editing={editing} selected={selected} small={small} onEdited={onEdited} />}
      {alone && !editing && (
        <>
          {['nw', 'ne', 'se', 'sw'].map((h) => <i key={h} className={`cv-size ${h}`} data-size={h} />)}
          {!group && SIDES.map((s) => <i key={s} className={`cv-dot ${s}`} data-dot={s} />)}
        </>
      )}
    </div>
  )
})

/** Text field that takes over its value when it is left. Escape too: nothing typed is thrown away. */
export function EditField({ value, multiline, placeholder, onDone }: { value: string; multiline?: boolean; placeholder: string; onDone: (v: string) => void }) {
  const ref = useRef<HTMLTextAreaElement & HTMLInputElement>(null)
  const done = useRef(onDone)
  done.current = onDone
  const finished = useRef(false)
  useEffect(() => {
    const el = ref.current!
    el.focus({ preventScroll: true })
    el.setSelectionRange(el.value.length, el.value.length)
    const first = el.value
    let last = first
    const note = () => (last = el.value)
    el.addEventListener('input', note)
    // also when the page is left while typing
    return () => {
      el.removeEventListener('input', note)
      if (last !== first && !finished.current) done.current(last)
    }
  }, [])
  const props = {
    ref,
    className: 'cv-edit',
    defaultValue: value,
    placeholder,
    'aria-label': placeholder,
    spellCheck: !!multiline,
    onBlur: (e: React.FocusEvent<HTMLInputElement | HTMLTextAreaElement>) => {
      finished.current = true
      onDone(e.target.value)
    },
    onKeyDown: (e: React.KeyboardEvent<HTMLInputElement | HTMLTextAreaElement>) => {
      e.stopPropagation()
      if (e.nativeEvent.isComposing) return
      if (e.key === 'Escape' || (e.key === 'Enter' && (!multiline || e.ctrlKey || e.metaKey))) {
        e.preventDefault()
        e.currentTarget.closest<HTMLElement>('.cv-stage')?.focus({ preventScroll: true }) // leaves the field, see onBlur
      }
    },
  }
  return multiline ? <textarea {...props} /> : <input {...props} />
}

function GroupLabel({ card, editing, onEdited }: { card: CardNode; editing: boolean; onEdited: (v: string) => void }) {
  if (editing) return <div className="cv-label"><EditField value={String(card.label ?? '')} placeholder={t('Name der Gruppe')} onDone={onEdited} /></div>
  return card.label ? <div className="cv-label">{String(card.label)}</div> : null
}

function Content({ card, note, editing, selected, small, onEdited }: Omit<Props, 'alone'>) {
  const body = `cv-body ${selected ? 'scrolls' : ''}`
  const file = String(card.file ?? '')
  if (card.type === 'text') {
    if (editing) return <EditField multiline value={card.text ?? ''} placeholder={t('Text schreiben')} onDone={onEdited} />
    return <div className={body}><TextBody text={String(card.text ?? '')} /></div>
  }
  if (card.type === 'link') {
    if (editing) return <EditField value={String(card.url ?? '')} placeholder={t('Adresse, z. B. https://…')} onDone={onEdited} />
    const href = safeHref(card.url)
    const url = href ? new URL(href) : null
    const rest = url ? decode(url.pathname + url.search).replace(/\/$/, '') : ''
    return (
      <button className="cv-link" data-open tabIndex={-1} title={href ?? undefined}>
        <Icon name="link" />
        <span>
          <b>{url ? url.host || decode(url.pathname) : String(card.url ?? '') || t('Link ohne Adresse')}</b>
          {url?.host && rest && <small>{rest}</small>}
        </span>
      </button>
    )
  }
  if (card.type !== 'file') return <div className="cv-missing">{t('Diese Art von Karte kennt Synapse nicht. Sie bleibt unverändert in der Datei.')}</div>
  if (isImage(file)) return <ImageBody file={file} />

  const icon: IconName = note ? 'note' : isCanvas(file) ? 'canvas' : isPdf(file) ? 'text' : 'note'
  const found = !!note || isPdf(file) || isCanvas(file)
  return (
    <>
      <button className="cv-title" data-open={found ? true : undefined} tabIndex={-1}>
        <Icon name={icon} />
        <span>{note ? titleOf(note.title) : baseOf(file).replace(/\.(md|canvas)$/i, '')}{card.subpath && <small> › {String(card.subpath).replace(/^#/, '')}</small>}</span>
      </button>
      {!small && note && <div className={body}><NoteBody note={note} subpath={card.subpath} /></div>}
      {!small && isPdf(file) && <PdfBody file={file} />}
      {!found && <div className="cv-missing">{/\.md$/i.test(file) ? t('Diese Notiz gibt es nicht mehr.') : t('Diese Datei kann hier nicht angezeigt werden.')}</div>}
    </>
  )
}

const decode = (s: string) => {
  try {
    return decodeURIComponent(s)
  } catch {
    return s
  }
}

/** HTML made by publish/render.ts, which lets nothing through that could run. Not clickable: a click is for the card. */
const Html = ({ html }: { html: string }) => <div className="cv-html" inert dangerouslySetInnerHTML={{ __html: html }} />

function useLoaded(load: () => Promise<string>, key: string) {
  const [state, setState] = useState<{ value?: string; failed?: boolean }>({})
  const ref = useRef(load)
  ref.current = load
  useEffect(() => {
    let gone = false
    ref.current().then((value) => !gone && setState({ value })).catch(() => !gone && setState({ failed: true }))
    return () => void (gone = true)
  }, [key])
  return state
}

function NoteBody({ note, subpath }: { note: NoteSummary; subpath?: string }) {
  const { value, failed } = useLoaded(() => notePreview(note, subpath), `${note.id}:${note.updated_at}:${subpath ?? ''}`)
  if (failed) return <p className="muted">{t('Vorschau nicht verfügbar')}</p>
  return value === undefined ? null : value ? <Html html={value} /> : <p className="muted">{t('Diese Notiz ist leer.')}</p>
}

/** Simple text is drawn at once, everything richer (tables, links, tasks, images) by the server's Markdown reader. */
const RICH = /\]\(|!\[|<|\||\$\$|==|~~|^\s*[-*+] \[|^\s+[-*+\d]|^#{1,6} |^```|__/m

function TextBody({ text }: { text: string }) {
  if (!text.trim()) return <p className="muted">{t('Leer. Doppelklick zum Schreiben.')}</p>
  return RICH.test(text) ? <RichText text={text} /> : <div className="cv-html" inert><Markdown text={text.replace(/\[\[(?:[^\]|]*\|)?([^\]]*)\]\]/g, '$1')} /></div>
}
function RichText({ text }: { text: string }) {
  const { value, failed } = useLoaded(() => textPreview(text), text)
  return failed ? <p>{text}</p> : value ? <Html html={value} /> : null
}

function ImageBody({ file }: { file: string }) {
  const [failed, setFailed] = useState(false)
  if (failed) return <div className="cv-missing">{t('Dieses Bild gibt es nicht mehr.')}<br />{baseOf(file)}</div>
  return <img className="cv-image" src={vaultFile(file)} alt={baseOf(file)} draggable={false} loading="lazy" onError={() => setFailed(true)} />
}

function PdfBody({ file }: { file: string }) {
  const { value, failed } = useLoaded(() => pdfPreview(vaultFile(file)), file)
  if (failed) return <div className="cv-missing">{t('Dieses PDF kann nicht angezeigt werden.')}</div>
  return <div className="cv-pdf">{value && <img src={value} alt="" draggable={false} />}</div>
}
