import { useMemo, useRef, useState } from 'react'
import { Icon } from '../../components/Icons'
import { lang, locale, t } from '../../i18n'
import { useMedia } from '../../useMedia'
import { QuickAdd, RowProps, type Ctx } from './ctx'
import { useKeepFocus, useRowDrag } from './drag'
import { newProperty } from './model'
import type { Property, Row } from './types'

const UNDATED = '' // data-drop of the list of entries without a date
const MAX_SHOWN = 4 // entries per day before "+ 3 more"
const FIRST_DAY = lang === 'de' ? 1 : 0 // weeks start on Monday or Sunday

// Days are handled as "2026-02-14", without any time zone.
const pad = (n: number) => String(n).padStart(2, '0')
const iso = (d: Date) => `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`
const parse = (day: string) => new Date(day + 'T00:00')
const plus = (day: string, n: number) => {
  const d = parse(day)
  d.setDate(d.getDate() + n)
  return iso(d)
}
const monthOf = (day: string) => day.slice(0, 7)

const monthName = new Intl.DateTimeFormat(locale, { month: 'long', year: 'numeric' })
const longDay = new Intl.DateTimeFormat(locale, { weekday: 'long', day: 'numeric', month: 'long' })
const weekday = new Intl.DateTimeFormat(locale, { weekday: 'short' })

/** The day of an entry, or "" if it has none (or something that is no date). */
function dayOf(row: Row, prop: Property): string {
  const v = row.cells[prop.id]
  const day = typeof v === 'string' ? v.slice(0, 10) : ''
  return /^\d{4}-\d\d-\d\d$/.test(day) && !isNaN(parse(day).getTime()) ? day : UNDATED
}

function weeksOf(month: string): string[][] {
  const first = `${month}-01`
  let day = plus(first, -((parse(first).getDay() - FIRST_DAY + 7) % 7))
  const weeks: string[][] = []
  do {
    weeks.push([0, 1, 2, 3, 4, 5, 6].map((i) => plus(day, i)))
    day = plus(day, 7)
  } while (monthOf(day) === month)
  return weeks
}

/** Month calendar by a date property. On a phone the days are small and the chosen one is listed below. */
export default function CalendarView(ctx: Ctx) {
  const { db, view, rows, editable } = ctx
  const phone = useMedia('(max-width: 720px)')
  const today = iso(new Date())
  const [month, setMonth] = useState(monthOf(today))
  const [day, setDay] = useState(today) // phone: the day that is listed
  const [full, setFull] = useState<string | null>(null) // day that shows all of its entries
  const [adding, setAdding] = useState<string | null>(null)
  const [said, setSaid] = useState('')
  const root = useRef<HTMLDivElement>(null)
  const keepFocus = useKeepFocus(root)

  const dates = db.properties.filter((p) => p.type === 'date')
  const prop = dates.find((p) => p.id === view.dateBy) ?? dates[0]
  const title = db.properties.find((p) => p.type === 'title') ?? db.properties[0]
  const color = db.properties.find((p) => p.type === 'status') ?? db.properties.find((p) => p.type === 'select')
  const weeks = useMemo(() => weeksOf(month), [month])
  const byDay = useMemo(() => {
    const m = new Map<string, Row[]>()
    if (prop) for (const r of rows) m.set(dayOf(r, prop), [...(m.get(dayOf(r, prop)) ?? []), r])
    return m
  }, [rows, prop])

  const move = (id: string, to: string) => {
    const old = db.rows.find((r) => r.id === id)?.cells[prop.id]
    if (typeof old === 'string' ? old.slice(0, 10) === to : !to) return
    // keeps a time of day that is part of the value
    ctx.setCell(id, prop.id, to ? to + (typeof old === 'string' && /^\d{4}-\d\d-\d\dT/.test(old) ? old.slice(10) : '') : null)
  }
  const { dragging, target, onPointerDown } = useRowDrag((id, { to }) => move(id, to))

  if (!prop)
    return (
      <div className="db-hint">
        {t('Für einen Kalender braucht die Datenbank eine Datums-Eigenschaft.')}{' '}
        {editable && <button className="btn small" onClick={() => ctx.update((d) => void d.properties.push(newProperty('date', t('Datum'))))}>{t('Datum hinzufügen')}</button>}
      </div>
    )

  const turn = (n: number) => {
    const d = parse(`${month}-01`)
    d.setMonth(d.getMonth() + n)
    setMonth(monthOf(iso(d)))
    setFull(null)
  }
  const add = (on: string, name: string) => ctx.addRow({ [title.id]: name, ...(on ? { [prop.id]: on } : {}) })

  const onKeyDown = (e: React.KeyboardEvent<HTMLElement>, r: Row) => {
    if (e.key === 'Enter' || e.key === ' ') {
      e.preventDefault()
      return e.currentTarget.click()
    }
    const step = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -7, ArrowDown: 7 }[e.key]
    if (!step) return
    e.preventDefault()
    if (!e.shiftKey) {
      const all = [...root.current!.querySelectorAll<HTMLElement>('[data-row]')]
      all[all.indexOf(e.currentTarget) + Math.sign(step)]?.focus()
      return
    }
    if (!editable) return
    const from = dayOf(r, prop)
    const to = from ? plus(from, step) : monthOf(today) === month ? today : `${month}-01`
    move(r.id, to)
    setMonth(monthOf(to))
    setDay(to)
    setFull(to)
    setSaid(t('Verschoben auf {day}', { day: longDay.format(parse(to)) }))
    keepFocus(r.id)
  }

  const entry = (r: Row, detailed = false) => {
    const option = color?.options?.find((o) => o.id === r.cells[color.id])
    return (
      <div
        key={r.id}
        data-row={r.id}
        className={`cal-entry ${detailed ? 'detailed' : ''} ${dragging === r.id ? 'dragged' : ''}`}
        role="button"
        tabIndex={0}
        title={(r.cells[title.id] as string) || t('Ohne Titel')}
        onPointerDown={editable ? onPointerDown : undefined}
        onKeyDown={(e) => onKeyDown(e, r)}
        onClick={(e) => ctx.open({ kind: 'row', row: r.id }, e)}
      >
        {option && <i className={`dot c-${option.color}`} />}
        <span>{(r.cells[title.id] as string) || t('Ohne Titel')}</span>
        {detailed && <small className="board-card-props"><RowProps db={db} row={r} props={db.properties.filter((p) => p.id !== title.id && p.id !== prop.id)} /></small>}
      </div>
    )
  }

  const dayCell = (d: string) => {
    const items = byDay.get(d) ?? []
    const cls = `cal-day ${monthOf(d) !== month ? 'outside' : ''} ${d === today ? 'today' : ''} ${dragging && target?.to === d ? 'over' : ''}`
    if (phone)
      return (
        <button key={d} data-drop={d} className={`${cls} ${d === day ? 'on' : ''}`} aria-label={`${longDay.format(parse(d))}, ${countLabel(items.length)}`} aria-pressed={d === day} onClick={() => setDay(d)}>
          <span className="cal-num">{Number(d.slice(8))}</span>
          <span className="cal-dots">{items.slice(0, 3).map((r) => <i key={r.id} />)}</span>
        </button>
      )
    const shown = full === d ? items : items.slice(0, items.length > MAX_SHOWN ? MAX_SHOWN - 1 : MAX_SHOWN)
    return (
      <div key={d} data-drop={d} className={cls} role="group" aria-label={longDay.format(parse(d))}>
        <div className="cal-day-head">
          {editable && <button className="cal-plus" title={t('Eintrag am {day}', { day: longDay.format(parse(d)) })} onClick={() => setAdding(d)}>+</button>}
          <span className="cal-num">{Number(d.slice(8))}</span>
        </div>
        {shown.map((r) => entry(r))}
        {items.length > shown.length && <button className="cal-more" onClick={() => setFull(d)}>{t('+ {n} weitere', { n: items.length - shown.length })}</button>}
        {adding === d && <DayInput onAdd={(name) => add(d, name)} onDone={() => setAdding(null)} />}
      </div>
    )
  }

  const undated = byDay.get(UNDATED) ?? []
  return (
    <div className={`cal ${phone ? 'small' : ''}`} ref={root} data-drag-root>
      <div className="cal-head">
        <b aria-live="polite">{monthName.format(parse(`${month}-01`))}</b>
        {editable && dates.length > 1 && (
          <select value={prop.id} aria-label={t('Datum')} onChange={(e) => ctx.updateView((v) => void (v.dateBy = e.target.value))}>
            {dates.map((p) => <option key={p.id} value={p.id}>{p.name}</option>)}
          </select>
        )}
        <span className="cal-nav">
          <button className="icon-btn" title={t('Voriger Monat')} onClick={() => turn(-1)}><Icon name="back" /></button>
          <button className="btn small" onClick={() => { setMonth(monthOf(today)); setDay(today) }}>{t('Heute')}</button>
          <button className="icon-btn" title={t('Nächster Monat')} onClick={() => turn(1)}><Icon name="chevron" /></button>
        </span>
      </div>
      <div className="cal-grid">
        {weeks[0].map((d) => <div key={d} className="cal-weekday">{weekday.format(parse(d))}</div>)}
        {weeks.flat().map(dayCell)}
      </div>
      {phone && (
        <div className="cal-list" data-drop={day}>
          <h4>{longDay.format(parse(day))}</h4>
          {(byDay.get(day) ?? []).map((r) => entry(r, true))}
          {editable && <QuickAdd key={day} className="board-add" label={t('+ Neu')} placeholder={t('Titel, dann Enter')} onAdd={(name) => add(day, name)} />}
        </div>
      )}
      {(undated.length > 0 || dragging) && (
        <div className={`cal-undated ${dragging && target?.to === UNDATED ? 'over' : ''}`} data-drop={UNDATED}>
          <h4>{t('Ohne Datum')}</h4>
          <div>{undated.map((r) => entry(r))}</div>
        </div>
      )}
      {editable && <div className="db-keys">{t('Enter: öffnen · Umschalt + Pfeiltasten: verschieben')}</div>}
      <div className="visually-hidden" aria-live="polite">{said}</div>
    </div>
  )
}

const countLabel = (n: number) => (n === 1 ? t('1 Eintrag') : t('{n} Einträge', { n }))

function DayInput({ onAdd, onDone }: { onAdd: (title: string) => void; onDone: () => void }) {
  const [text, setText] = useState('')
  const done = useRef(false)
  const finish = (save: boolean) => {
    if (done.current) return // removing the field also makes it lose the focus
    done.current = true
    if (save && text.trim()) onAdd(text.trim())
    onDone()
  }
  return (
    <input
      className="quick-add"
      autoFocus
      value={text}
      placeholder={t('Titel, dann Enter')}
      onChange={(e) => setText(e.target.value)}
      onKeyDown={(e) => {
        if (e.key === 'Enter' || e.key === 'Escape') {
          e.preventDefault()
          e.stopPropagation()
          finish(e.key === 'Enter')
        }
      }}
      onBlur={() => finish(true)}
    />
  )
}
