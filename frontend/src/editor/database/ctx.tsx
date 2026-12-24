import { useState } from 'react'
import { Icon } from '../../components/Icons'
import { locale } from '../../i18n'
import { displayValue } from './model'
import type { Cell, DbAttrs, Option, Property, Row, View } from './types'

export type Pop =
  | { kind: 'prop'; prop: string }
  | { kind: 'options'; row: string; prop: string }
  | { kind: 'filter' }
  | { kind: 'sort' }
  | { kind: 'addView' }
  | { kind: 'row'; row: string }
  | null

/** What every view of a database gets. */
export interface Ctx {
  db: DbAttrs
  view: View
  rows: Row[]
  editable: boolean
  update: (fn: (d: DbAttrs) => void) => void
  updateView: (fn: (v: View) => void) => void
  setCell: (row: string, prop: string, value: Cell) => void
  addRow: (cells?: Record<string, Cell>) => string
  open: (p: Pop, e: { currentTarget: EventTarget }) => void
  close: () => void
}

type FieldProps = { value: string; onText: (text: string) => void; long?: boolean } & Omit<React.InputHTMLAttributes<HTMLInputElement> & React.TextareaHTMLAttributes<HTMLTextAreaElement>, 'value' | 'onChange' | 'onBlur'>
/** A text field that shows what was typed at once: the note takes it over a moment later, and until then the cursor would jump to the end. */
export function Field({ value, onText, long, ...rest }: FieldProps) {
  const [own, setOwn] = useState<string | null>(null)
  const props = {
    ...rest,
    value: own ?? value,
    onChange: (e: React.ChangeEvent<HTMLInputElement | HTMLTextAreaElement>) => {
      setOwn(e.target.value)
      onText(e.target.value)
    },
    onBlur: () => setOwn(null),
  }
  return long ? <textarea {...props} /> : <input {...props} />
}

export function Tag({ option }: { option: Option }) {
  return <span className={`tag c-${option.color}`}>{option.name}</span>
}

const shortDate = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'short' })

/** The filled properties of an entry, small, as on a card. */
export function RowProps({ db, row, props }: { db: DbAttrs; row: Row; props: Property[] }) {
  return props.map((p) => {
    const v = row.cells[p.id]
    if (p.type === 'select' || p.type === 'status' || p.type === 'multi_select')
      return (Array.isArray(v) ? v : v ? [v as string] : []).map((id) => {
        const o = p.options?.find((x) => x.id === id)
        return o ? <Tag key={p.id + id} option={o} /> : null
      })
    const text = displayValue(db, row, p)
    if (!text || text === '✗') return null
    const day = p.type === 'date' && typeof v === 'string' ? new Date(v.slice(0, 10) + 'T00:00') : null
    return (
      <span key={p.id} className="board-prop" title={p.name}>
        {p.type === 'date' && <Icon name="calendar" />}
        {(p.type === 'number' || p.type === 'formula' || p.type === 'text') && <span className="board-prop-name">{p.name}</span>}
        {day && !isNaN(day.getTime()) ? shortDate.format(day) : text}
      </span>
    )
  })
}

/** "+ New" that turns into a field: Enter adds an entry and waits for the next one. */
export function QuickAdd({ label, className, placeholder, onAdd }: { label: string; className: string; placeholder: string; onAdd: (title: string) => void }) {
  const [text, setText] = useState<string | null>(null)
  if (text === null) return <button className={className} onClick={() => setText('')}>{label}</button>
  const add = () => text.trim() && onAdd(text.trim())
  return (
    <input
      className="quick-add"
      autoFocus
      value={text}
      placeholder={placeholder}
      aria-label={placeholder}
      onChange={(e) => setText(e.target.value)}
      onKeyDown={(e) => {
        if (e.key === 'Enter') {
          e.preventDefault()
          add()
          setText('')
        }
        if (e.key === 'Escape') {
          e.stopPropagation()
          setText(null)
        }
      }}
      onBlur={() => {
        add()
        setText(null)
      }}
    />
  )
}
