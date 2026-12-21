import { useRef, useState } from 'react'
import { t } from '../../i18n'
import { uid } from '../doc'
import { QuickAdd, RowProps, Tag, type Ctx } from './ctx'
import { useKeepFocus, useRowDrag, type Target } from './drag'
import { COLORS, type Option, type Row } from './types'

const NONE = '' // data-drop of the column for entries without a value

/** Kanban board: one column per option of a select or status property. */
export default function BoardView(ctx: Ctx) {
  const { db, view, rows, editable } = ctx
  const groupable = db.properties.filter((p) => p.type === 'select' || p.type === 'status')
  const group = groupable.find((p) => p.id === view.groupBy) ?? groupable[0]
  const title = db.properties.find((p) => p.type === 'title') ?? db.properties[0]
  const root = useRef<HTMLDivElement>(null)
  const keepFocus = useKeepFocus(root)
  const [said, setSaid] = useState('') // for screen readers

  const move = (id: string, { to, before }: Target) =>
    ctx.update((d) => {
      const from = d.rows.findIndex((r) => r.id === id)
      if (from < 0) return
      const [row] = d.rows.splice(from, 1)
      row.cells[group.id] = to || null
      // with a sort order the position follows from it
      const at = view.sort ? from : before ? d.rows.findIndex((r) => r.id === before) : d.rows.length
      d.rows.splice(at < 0 ? d.rows.length : at, 0, row)
    })
  const { dragging, target, onPointerDown } = useRowDrag(move)

  if (!group) return <div className="db-hint">{t('Für ein Board braucht die Datenbank eine Status- oder Auswahl-Eigenschaft.')}</div>

  const options = group.options ?? []
  const valueOf = (r: Row) => (options.some((o) => o.id === r.cells[group.id]) ? (r.cells[group.id] as string) : NONE)
  const columns: { id: string; option?: Option; items: Row[] }[] = [
    ...options.map((o) => ({ id: o.id, option: o, items: rows.filter((r) => valueOf(r) === o.id) })),
    { id: NONE, items: rows.filter((r) => valueOf(r) === NONE) },
  ].filter((c) => c.id !== NONE || c.items.length > 0 || dragging || !options.length)
  const shown = db.properties.filter((p) => p.id !== title.id && p.id !== group.id)

  const onKeyDown = (e: React.KeyboardEvent<HTMLElement>, r: Row, col: number, index: number) => {
    if (e.key === 'Enter' || e.key === ' ') {
      e.preventDefault()
      return e.currentTarget.click()
    }
    const step = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] }[e.key]
    if (!step) return
    e.preventDefault()
    const [dx, dy] = step
    if (!e.shiftKey) {
      const next = columns[col + dx]?.items
      const other = dx ? next?.[Math.min(index, next.length - 1)] : columns[col].items[index + dy]
      if (other) root.current?.querySelector<HTMLElement>(`[data-row="${CSS.escape(other.id)}"]`)?.focus()
      return
    }
    if (!editable) return
    const items = columns[col].items
    if (dx && columns[col + dx]) {
      const to = columns[col + dx]
      move(r.id, { to: to.id, before: to.items[index]?.id ?? null })
      setSaid(t('Verschoben nach {name}', { name: to.option?.name ?? t('Ohne {name}', { name: group.name }) }))
      keepFocus(r.id)
    } else if (dy && items[index + dy] && !view.sort) {
      move(r.id, { to: columns[col].id, before: (dy < 0 ? items[index - 1] : items[index + 2])?.id ?? null })
      keepFocus(r.id)
    }
  }

  return (
    <>
      {editable && groupable.length > 1 && (
        <div className="db-config">
          {t('Gruppieren nach')}
          <select value={group.id} onChange={(e) => ctx.updateView((v) => void (v.groupBy = e.target.value))}>
            {groupable.map((p) => <option key={p.id} value={p.id}>{p.name}</option>)}
          </select>
        </div>
      )}
      <div className="board" ref={root} data-drag-root>
        {columns.map((col, c) => {
          const over = dragging && target?.to === col.id
          return (
            <div key={col.id} data-drop={col.id} className={`board-col ${over ? 'over' : ''}`} role="group" aria-label={col.option?.name ?? t('Ohne {name}', { name: group.name })}>
              <div className="board-head">
                {col.option ? <Tag option={col.option} /> : <span className="tag c-gray">{t('Ohne {name}', { name: group.name })}</span>}
                <span className="board-count">{col.items.length}</span>
              </div>
              {col.items.map((r, i) => (
                <div
                  key={r.id}
                  data-row={r.id}
                  className={`board-card ${dragging === r.id ? 'dragged' : ''} ${over && !view.sort && target.before === r.id ? 'before' : ''}`}
                  role="button"
                  tabIndex={0}
                  onPointerDown={editable ? onPointerDown : undefined}
                  onKeyDown={(e) => onKeyDown(e, r, c, i)}
                  onClick={(e) => ctx.open({ kind: 'row', row: r.id }, e)}
                >
                  <div className="board-card-title">{(r.cells[title.id] as string) || t('Ohne Titel')}</div>
                  <div className="board-card-props"><RowProps db={db} row={r} props={shown} /></div>
                </div>
              ))}
              {editable && (
                <QuickAdd
                  className="board-add"
                  label={t('+ Neu')}
                  placeholder={t('Titel, dann Enter')}
                  onAdd={(name) => ctx.addRow({ [title.id]: name, ...(col.id ? { [group.id]: col.id } : {}) })}
                />
              )}
            </div>
          )
        })}
        {editable && (
          <div className="board-new-col">
            <QuickAdd
              className="board-add"
              label={t('+ Spalte')}
              placeholder={t('Name der Spalte')}
              onAdd={(name) =>
                ctx.update((d) => {
                  const p = d.properties.find((x) => x.id === group.id)!
                  p.options = [...(p.options ?? []), { id: uid(), name, color: COLORS[(p.options?.length ?? 0) % COLORS.length] }]
                })
              }
            />
          </div>
        )}
      </div>
      {editable && <div className="db-keys">{t('Enter: öffnen · Umschalt + Pfeiltasten: verschieben')}</div>}
      <div className="visually-hidden" aria-live="polite">{said}</div>
    </>
  )
}
