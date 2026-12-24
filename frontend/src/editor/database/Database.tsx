import { usePhone } from '../../useMedia'
import { useBack } from '../../back'
import MoreMenu from '../../components/MoreMenu'
import { Node, mergeAttributes } from '@tiptap/core'
import { NodeViewWrapper, ReactNodeViewRenderer, type ReactNodeViewProps } from '@tiptap/react'
import { useEffect, useMemo, useRef, useState } from 'react'
import { uid } from '../doc'
import { Icon } from '../../components/Icons'
import BoardView from './Board'
import CalendarView from './Calendar'
import Chart from './Chart'
import { Field, Tag, type Ctx, type Pop } from './ctx'
import { t } from '../../i18n'
import { compile, FUNCTION_NAMES } from './formula'
import { changeType, displayValue, emptyDatabase, FILTER_OPS, newProperty, newView, normalize, numericValue, OP_LABEL, renamed, VIEW_NAME, VIEW_TYPES, visibleRows } from './model'
import { COLORS, TYPE_ICON, TYPE_LABEL, type Cell, type Color, type DbAttrs, type Filter, type Option, type Property, type PropType, type Row, type View } from './types'

interface PopState {
  pop: Pop
  x: number
  y: number
}

const clone = <T,>(v: T): T => JSON.parse(JSON.stringify(v))

function DatabaseView({ node, updateAttributes, deleteNode, editor, getPos }: ReactNodeViewProps) {
  const db = useMemo(() => normalize(node.attrs), [node.attrs])
  const editable = editor.isEditable
  const [viewId, setViewId] = useState<string | undefined>(db.views[0]?.id)
  const [pop, setPop] = useState<PopState | null>(null)
  const root = useRef<HTMLDivElement>(null)
  const view = db.views.find((v) => v.id === viewId) ?? db.views[0]
  const rows = useMemo(() => (view ? visibleRows(db, view) : db.rows), [db, view])

  const phone = usePhone()
  useBack(() => setPop(null), !!pop)

  const update = (fn: (d: DbAttrs) => void) => {
    // from the note itself: what is drawn may be one change behind
    const at = getPos()
    const now = at === undefined ? null : editor.state.doc.nodeAt(at)
    const next = clone(now?.type.name === 'database' ? normalize(now.attrs) : db)
    fn(next)
    updateAttributes(next)
  }
  const updateView = (fn: (v: View) => void) =>
    update((d) => {
      const v = d.views.find((x) => x.id === view.id)
      if (v) fn(v)
    })
  const setCell = (rowId: string, propId: string, value: Cell) =>
    update((d) => {
      const r = d.rows.find((x) => x.id === rowId)
      if (r) r.cells[propId] = value
    })
  const addRow = (cells: Record<string, Cell> = {}) => {
    const id = uid()
    update((d) => void d.rows.push({ id, cells }))
    return id
  }

  const open = (p: Pop, e: { currentTarget: EventTarget }) => {
    const box = root.current!.getBoundingClientRect()
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect()
    setPop({ pop: p, x: r.left - box.left, y: r.bottom - box.top + 4 })
  }

  const show = (pop: Pop) => setPop({ pop, x: 0, y: 0 }) // on a phone it comes from the bottom, wherever the button is

  useEffect(() => {
    if (!pop) return
    const close = (e: MouseEvent) => {
      if (!(e.target as HTMLElement).closest('.db-pop')) setPop(null)
    }
    window.addEventListener('mousedown', close)
    return () => window.removeEventListener('mousedown', close)
  }, [pop])

  const removeView = () => {
    update((d) => void (d.views = d.views.filter((x) => x.id !== view.id)))
    setViewId(db.views.find((x) => x.id !== view.id)?.id)
  }
  const removeAll = () => confirm(t('Datenbank löschen?')) && deleteNode()

  if (!view) return <NodeViewWrapper className="db" />

  const ctx: Ctx = { db, view, rows, editable, update, updateView, setCell, addRow, open, close: () => setPop(null) }

  return (
    <NodeViewWrapper className="db" contentEditable={false} ref={root}>
      <div className="db-head">
        <Field
          className="db-title"
          value={db.title}
          placeholder={t('Ohne Titel')}
          readOnly={!editable}
          onText={(text) => update((d) => void (d.title = text))}
        />
        <div className="db-tools">
          {editable && phone && (
            <>
              <button className="db-new" onClick={() => addRow()}>{t('Neu')}</button>
              <MoreMenu items={[
                { icon: 'sliders', label: view.filters.length ? `${t('Filter')} · ${view.filters.length}` : t('Filter'), on: view.filters.length > 0, run: () => show({ kind: 'filter' }) },
                { icon: 'swap', label: t('Sortieren'), on: !!view.sort, run: () => show({ kind: 'sort' }) },
                { icon: 'plus', label: t('Ansicht hinzufügen'), run: () => show({ kind: 'addView' }) },
                db.views.length > 1 && { icon: 'x', label: t('Ansicht entfernen'), run: removeView },
                { icon: 'trash', label: t('Datenbank löschen'), danger: true, run: removeAll },
              ]} />
            </>
          )}
          {editable && !phone && (
            <>
              <button className={view.filters.length ? 'on' : ''} onClick={(e) => open({ kind: 'filter' }, e)}>
                {t('Filter')}{view.filters.length ? ` · ${view.filters.length}` : ''}
              </button>
              <button className={view.sort ? 'on' : ''} onClick={(e) => open({ kind: 'sort' }, e)}>{t('Sortieren')}</button>
              <button className="db-new" onClick={() => addRow()}>{t('Neu')}</button>
            </>
          )}
        </div>
      </div>

      <div className="db-tabs">
        {db.views.map((v) => (
          <button
            key={v.id}
            className={v.id === view.id ? 'on' : ''}
            onClick={() => setViewId(v.id)}
            onDoubleClick={() => {
              if (!editable) return
              const name = prompt(t('Name der Ansicht'), v.name)
              if (name) update((d) => void (d.views.find((x) => x.id === v.id)!.name = name))
            }}
          >
            <span className="db-tab-icon"><Icon name={VIEW_TYPES.includes(v.type) ? v.type : 'table'} /></span>
            {v.name}
          </button>
        ))}
        {editable && !phone && (
          <button className="db-tab-add" title={t('Ansicht hinzufügen')} onClick={(e) => open({ kind: 'addView' }, e)}>+</button>
        )}
        {editable && !phone && (
          <span className="db-tab-end">
            {db.views.length > 1 && (
              <button
                title={t('Ansicht löschen')}
                onClick={removeView}
              >
                {t('Ansicht entfernen')}
              </button>
            )}
            <button title={t('Datenbank löschen')} onClick={removeAll}>{t('Löschen')}</button>
          </span>
        )}
      </div>

      {view.type === 'board' ? <BoardView {...ctx} /> : view.type === 'calendar' ? <CalendarView {...ctx} /> : view.type === 'chart' ? <ChartView {...ctx} /> : <TableView {...ctx} />}

      {pop && (
        <div className="db-pop" style={{ left: Math.max(0, Math.min(pop.x, (root.current?.clientWidth ?? 600) - 290)), top: pop.y }}>
          <Popover state={pop.pop} {...ctx} onViewAdded={setViewId} />
        </div>
      )}
    </NodeViewWrapper>
  )
}

// ---- cells ------------------------------------------------------------------------

function CellView({ ctx, row, prop }: { ctx: Ctx; row: Row; prop: Property }) {
  const v = row.cells[prop.id]
  const set = (value: Cell) => ctx.setCell(row.id, prop.id, value)
  const ro = !ctx.editable
  switch (prop.type) {
    case 'title':
    case 'text':
      return (
        <Field
          className={`cell-input ${prop.type === 'title' ? 'title' : ''}`}
          value={typeof v === 'string' ? v : ''}
          readOnly={ro}
          placeholder={prop.type === 'title' ? t('Ohne Titel') : ''}
          onText={set}
        />
      )
    case 'url':
      return (
        <span className="cell-url">
          <Field className="cell-input" value={typeof v === 'string' ? v : ''} readOnly={ro} onText={set} />
          {typeof v === 'string' && v && (
            <a href={/^https?:/.test(v) ? v : `https://${v}`} target="_blank" rel="noreferrer">↗</a>
          )}
        </span>
      )
    case 'number':
      return (
        <Field
          className="cell-input num"
          type="number"
          value={typeof v === 'number' ? String(v) : ''}
          readOnly={ro}
          onText={(text) => set(text === '' ? null : Number(text))}
        />
      )
    case 'checkbox':
      return <input type="checkbox" className="cell-check" checked={v === true} disabled={ro} onChange={(e) => set(e.target.checked)} />
    case 'date':
      return (
        <input
          className="cell-input"
          type="date"
          value={typeof v === 'string' ? v.slice(0, 10) : ''}
          readOnly={ro}
          onChange={(e) => set(e.target.value || null)}
        />
      )
    case 'select':
    case 'status':
    case 'multi_select': {
      const ids = Array.isArray(v) ? v : v ? [v as string] : []
      const opts = ids.map((id) => prop.options?.find((o) => o.id === id)).filter(Boolean) as Option[]
      return (
        <button className="cell-tags" disabled={ro} onClick={(e) => ctx.open({ kind: 'options', row: row.id, prop: prop.id }, e)}>
          {opts.map((o) => <Tag key={o.id} option={o} />)}
          {!opts.length && <span className="cell-empty"> </span>}
        </button>
      )
    }
    case 'formula': {
      const text = displayValue(ctx.db, row, prop)
      return <span className={`cell-formula ${text.startsWith('⚠') ? 'err' : ''}`} title={text}>{text}</span>
    }
  }
}

// ---- views ------------------------------------------------------------------------

function TableView(ctx: Ctx) {
  const { db, rows, editable } = ctx
  const sums = db.properties.map((p) =>
    p.type === 'number' || p.type === 'formula'
      ? rows.reduce<number | null>((s, r) => {
          const n = numericValue(db, r, p)
          return n === null ? s : (s ?? 0) + n
        }, null)
      : null,
  )
  return (
    <div className="db-table-wrap">
      <table className="db-table">
        <thead>
          <tr>
            {db.properties.map((p) => (
              <th key={p.id} className={`t-${p.type}`}>
                <button disabled={!editable} onClick={(e) => ctx.open({ kind: 'prop', prop: p.id }, e)}>
                  <span className="prop-icon"><Icon name={TYPE_ICON[p.type]} /></span>
                  {p.name}
                </button>
              </th>
            ))}
            {editable && (
              <th className="db-add-col">
                <button
                  title={t('Eigenschaft hinzufügen')}
                  onClick={(e) => {
                    const p = newProperty('text', t('Eigenschaft'))
                    ctx.update((d) => void d.properties.push(p))
                    ctx.open({ kind: 'prop', prop: p.id }, e)
                  }}
                >
                  +
                </button>
              </th>
            )}
          </tr>
        </thead>
        <tbody>
          {rows.map((r) => (
            <tr key={r.id}>
              {db.properties.map((p, i) => (
                <td key={p.id} className={`t-${p.type}`}>
                  {i === 0 && editable && (
                    <button
                      className="row-del"
                      title={t('Zeile löschen')}
                      onClick={() => ctx.update((d) => void (d.rows = d.rows.filter((x) => x.id !== r.id)))}
                    >
                      ×
                    </button>
                  )}
                  <CellView ctx={ctx} row={r} prop={p} />
                </td>
              ))}
              {editable && <td />}
            </tr>
          ))}
        </tbody>
        <tfoot>
          <tr>
            {db.properties.map((p, i) => (
              <td key={p.id} className={`t-${p.type}`}>
                {i === 0 && editable ? (
                  <button className="db-add-row" onClick={() => ctx.addRow()}>{t('+ Neue Zeile')}</button>
                ) : i === 0 ? (
                  <span className="db-count">{rows.length === 1 ? t('1 Eintrag') : t('{n} Einträge', { n: rows.length })}</span>
                ) : sums[i] !== null ? (
                  <span className="db-sum">Σ {Math.round(sums[i]! * 100) / 100}</span>
                ) : null}
              </td>
            ))}
            {editable && <td />}
          </tr>
        </tfoot>
      </table>
    </div>
  )
}

function ChartView(ctx: Ctx) {
  const { db, view, rows, editable } = ctx
  const cfg = view.chart ?? { kind: 'bar', x: db.properties[0].id, agg: 'count' as const }
  const numeric = db.properties.filter((p) => p.type === 'number' || p.type === 'formula')
  const set = (patch: Partial<typeof cfg>) => ctx.updateView((v) => void (v.chart = { ...cfg, ...patch }))
  return (
    <>
      {editable && (
        <div className="db-config">
          <select value={cfg.kind} onChange={(e) => set({ kind: e.target.value as typeof cfg.kind })}>
            <option value="bar">{t('Balken')}</option>
            <option value="line">{t('Linie')}</option>
            <option value="donut">{t('Ring')}</option>
          </select>
          {t('nach')}
          <select value={cfg.x} onChange={(e) => set({ x: e.target.value })}>
            {db.properties.filter((p) => p.type !== 'formula').map((p) => <option key={p.id} value={p.id}>{p.name}</option>)}
          </select>
          {t('Wert')}
          <select
            value={cfg.y ? `${cfg.agg}:${cfg.y}` : 'count'}
            onChange={(e) => {
              const [agg, y] = e.target.value.split(':')
              set(e.target.value === 'count' ? { agg: 'count', y: undefined } : { agg: agg as 'sum' | 'avg', y })
            }}
          >
            <option value="count">{t('Anzahl')}</option>
            {numeric.flatMap((p) => [
              <option key={'s' + p.id} value={`sum:${p.id}`}>{t('Summe {name}', { name: p.name })}</option>,
              <option key={'a' + p.id} value={`avg:${p.id}`}>{t('Ø {name}', { name: p.name })}</option>,
            ])}
          </select>
        </div>
      )}
      <Chart db={db} rows={rows} config={cfg} />
    </>
  )
}

// ---- popovers ------------------------------------------------------------------------

function Popover({ state, onViewAdded, ...ctx }: Ctx & { state: Pop; onViewAdded: (id: string) => void }) {
  if (!state) return null
  switch (state.kind) {
    case 'prop':
      return <PropertyMenu ctx={ctx} propId={state.prop} />
    case 'options':
      return <OptionPicker ctx={ctx} rowId={state.row} propId={state.prop} />
    case 'filter':
      return <FilterMenu ctx={ctx} />
    case 'sort':
      return <SortMenu ctx={ctx} />
    case 'row':
      return <RowEditor ctx={ctx} rowId={state.row} />
    case 'addView':
      return (
        <div className="pop-list">
          {VIEW_TYPES.map((type) => (
            <button
              key={type}
              onClick={() => {
                const v = newView(type, ctx.db)
                ctx.update((d) => void d.views.push(v))
                onViewAdded(v.id)
                ctx.close()
              }}
            >
              <Icon name={type} /> {VIEW_NAME[type]}
            </button>
          ))}
        </div>
      )
  }
}

function PropertyMenu({ ctx, propId }: { ctx: Ctx; propId: string }) {
  const first = useRef<DbAttrs>(ctx.db)
  const prop = ctx.db.properties.find((p) => p.id === propId)
  if (!prop) return null
  const edit = (fn: (p: Property) => void) => ctx.update((d) => fn(d.properties.find((p) => p.id === propId)!))
  // from what the formulas said when the menu was opened: half a name may be the name of another property
  const rename = (name: string) => ctx.update((d) => {
    const from = first.current.properties.find((p) => p.id === propId)?.name
    for (const p of d.properties) {
      const formula = p.id !== propId && from && first.current.properties.find((x) => x.id === p.id)?.formula
      if (formula) p.formula = renamed(formula, from, name)
    }
    d.properties.find((p) => p.id === propId)!.name = name
  })
  /** Filters know an option by its name, so they get the new one, too. */
  const renameOption = (id: string, name: string) => ctx.update((d) => {
    const from = first.current.properties.find((p) => p.id === propId)?.options?.find((x) => x.id === id)?.name
    for (const v of d.views) {
      const then = first.current.views.find((x) => x.id === v.id)?.filters
      v.filters.forEach((f, i) => { if (from && f.prop === propId && then?.[i]?.value === from) f.value = name })
    }
    d.properties.find((p) => p.id === propId)!.options!.find((x) => x.id === id)!.name = name
  })
  let formulaError = ''
  if (prop.type === 'formula' && prop.formula?.trim()) {
    try {
      compile(prop.formula)
    } catch (e) {
      formulaError = (e as Error).message
    }
  }
  const types = (Object.keys(TYPE_LABEL) as PropType[]).filter((ty) => ty !== 'title' || prop.type === 'title')
  return (
    <div className="pop-form">
      <Field className="pop-input" value={prop.name} autoFocus onText={rename} />
      {prop.type !== 'title' && (
        <label>
          {t('Typ')}
          <select
            value={prop.type}
            onChange={(e) => ctx.update((d) => changeType(d, propId, e.target.value as PropType))}
          >
            {types.map((ty) => <option key={ty} value={ty}>{TYPE_LABEL[ty]}</option>)}
          </select>
        </label>
      )}
      {prop.type === 'formula' && (
        <>
          <Field
            long
            className="pop-formula"
            value={prop.formula ?? ''}
            placeholder={`if(prop("${t('Erledigt')}"), "✓", "")`}
            spellCheck={false}
            onText={(text) => edit((p) => void (p.formula = text))}
          />
          <div className={`pop-help ${formulaError ? 'err' : ''}`}>
            {formulaError || t('Eigenschaften: {list}', { list: ctx.db.properties.filter((p) => p.id !== propId).map((p) => `prop("${p.name}")`).join(', ') })}
          </div>
          <div className="pop-help">{t('Funktionen: {list}', { list: FUNCTION_NAMES.join(', ') })}</div>
        </>
      )}
      {(prop.type === 'select' || prop.type === 'multi_select' || prop.type === 'status') && (
        <div className="pop-options">
          {(prop.options ?? []).map((o) => (
            <div key={o.id} className="pop-option">
              <button
                className={`dot c-${o.color}`}
                title={t('Farbe wechseln')}
                onClick={() =>
                  edit((p) => {
                    const x = p.options!.find((y) => y.id === o.id)!
                    x.color = COLORS[(COLORS.indexOf(x.color) + 1) % COLORS.length] as Color
                  })
                }
              />
              <Field value={o.name} onText={(name) => renameOption(o.id, name)} />
              <button title={t('Entfernen')} onClick={() => edit((p) => void (p.options = p.options!.filter((y) => y.id !== o.id)))}>×</button>
            </div>
          ))}
          <button
            className="pop-link"
            onClick={() => edit((p) => void (p.options = [...(p.options ?? []), { id: uid(), name: t('Neu'), color: COLORS[(p.options?.length ?? 0) % COLORS.length] }]))}
          >
            {t('+ Option')}
          </button>
        </div>
      )}
      <div className="pop-row">
        <button onClick={() => (ctx.updateView((v) => void (v.sort = { prop: propId, dir: 'asc' })), ctx.close())}>{t('↑ Aufsteigend')}</button>
        <button onClick={() => (ctx.updateView((v) => void (v.sort = { prop: propId, dir: 'desc' })), ctx.close())}>{t('↓ Absteigend')}</button>
      </div>
      {prop.type !== 'title' && (
        <button
          className="pop-danger"
          onClick={() => {
            ctx.update((d) => {
              d.properties = d.properties.filter((p) => p.id !== propId)
              d.views.forEach((v) => {
                v.filters = v.filters.filter((f) => f.prop !== propId)
                if (v.sort?.prop === propId) v.sort = undefined
              })
            })
            ctx.close()
          }}
        >
          {t('Eigenschaft löschen')}
        </button>
      )}
    </div>
  )
}

function OptionPicker({ ctx, rowId, propId }: { ctx: Ctx; rowId: string; propId: string }) {
  const [q, setQ] = useState('')
  const prop = ctx.db.properties.find((p) => p.id === propId)!
  const row = ctx.db.rows.find((r) => r.id === rowId)
  if (!row) return null
  const multi = prop.type === 'multi_select'
  const current = row.cells[propId]
  const selected = new Set(Array.isArray(current) ? current : current ? [current as string] : [])
  const options = (prop.options ?? []).filter((o) => o.name.toLowerCase().includes(q.trim().toLowerCase()))
  const pick = (id: string) => {
    if (multi) {
      const next = new Set(selected)
      if (next.has(id)) next.delete(id)
      else next.add(id)
      ctx.setCell(rowId, propId, [...next])
    } else {
      ctx.setCell(rowId, propId, selected.has(id) ? null : id)
      ctx.close()
    }
  }
  const create = () => {
    const id = uid()
    ctx.update((d) => {
      const p = d.properties.find((x) => x.id === propId)!
      p.options = [...(p.options ?? []), { id, name: q.trim(), color: COLORS[(p.options?.length ?? 0) % COLORS.length] }]
      const r = d.rows.find((x) => x.id === rowId)!
      r.cells[propId] = multi ? [...selected, id] : id
    })
    setQ('')
    if (!multi) ctx.close()
  }
  return (
    <div className="pop-list">
      <input
        className="pop-input"
        autoFocus
        placeholder={t('Suchen oder anlegen')}
        value={q}
        onChange={(e) => setQ(e.target.value)}
        onKeyDown={(e) => {
          if (e.key === 'Enter' && q.trim()) {
            const hit = options.find((o) => o.name.toLowerCase() === q.trim().toLowerCase())
            if (hit) pick(hit.id)
            else create()
          }
        }}
      />
      {options.map((o) => (
        <button key={o.id} className={selected.has(o.id) ? 'on' : ''} onClick={() => pick(o.id)}>
          <Tag option={o} />
          {selected.has(o.id) && <span className="pop-check">✓</span>}
        </button>
      ))}
      {q.trim() && !options.some((o) => o.name.toLowerCase() === q.trim().toLowerCase()) && (
        <button onClick={create}>{t('+ „{name}“ anlegen', { name: q.trim() })}</button>
      )}
    </div>
  )
}

function FilterMenu({ ctx }: { ctx: Ctx }) {
  const { db, view } = ctx
  const setFilters = (fn: (f: Filter[]) => void) => ctx.updateView((v) => fn(v.filters))
  return (
    <div className="pop-form wide">
      {view.filters.length === 0 && <div className="pop-help">{t('Keine Filter – alle Einträge werden angezeigt.')}</div>}
      {view.filters.map((f, i) => {
        const prop = db.properties.find((p) => p.id === f.prop)
        const ops = prop ? FILTER_OPS[prop.type] : []
        const needsValue = !['empty', 'not_empty', 'checked', 'unchecked'].includes(f.op)
        return (
          <div key={i} className="pop-row">
            <select
              value={f.prop}
              onChange={(e) =>
                setFilters((fs) => {
                  const p = db.properties.find((x) => x.id === e.target.value)!
                  fs[i] = { prop: p.id, op: FILTER_OPS[p.type][0], value: '' }
                })
              }
            >
              {db.properties.map((p) => <option key={p.id} value={p.id}>{p.name}</option>)}
            </select>
            <select value={f.op} onChange={(e) => setFilters((fs) => void (fs[i].op = e.target.value as Filter['op']))}>
              {ops.map((o) => <option key={o} value={o}>{OP_LABEL[o]}</option>)}
            </select>
            {needsValue &&
              (prop && (prop.type === 'select' || prop.type === 'status' || prop.type === 'multi_select') ? (
                <select value={f.value ?? ''} onChange={(e) => setFilters((fs) => void (fs[i].value = e.target.value))}>
                  <option value="">–</option>
                  {prop.options?.map((o) => <option key={o.id} value={o.name}>{o.name}</option>)}
                </select>
              ) : (
                <Field
                  type={prop?.type === 'date' ? 'date' : prop?.type === 'number' ? 'number' : 'text'}
                  value={f.value ?? ''}
                  onText={(text) => setFilters((fs) => void (fs[i].value = text))}
                />
              ))}
            <button onClick={() => setFilters((fs) => void fs.splice(i, 1))}>×</button>
          </div>
        )
      })}
      <button
        className="pop-link"
        onClick={() => setFilters((fs) => void fs.push({ prop: db.properties[0].id, op: FILTER_OPS[db.properties[0].type][0], value: '' }))}
      >
        {t('+ Filter')}
      </button>
    </div>
  )
}

function SortMenu({ ctx }: { ctx: Ctx }) {
  const { db, view } = ctx
  return (
    <div className="pop-form">
      <div className="pop-row">
        <select
          value={view.sort?.prop ?? ''}
          onChange={(e) => ctx.updateView((v) => void (v.sort = e.target.value ? { prop: e.target.value, dir: v.sort?.dir ?? 'asc' } : undefined))}
        >
          <option value="">{t('Unsortiert')}</option>
          {db.properties.map((p) => <option key={p.id} value={p.id}>{p.name}</option>)}
        </select>
        {view.sort && (
          <select value={view.sort.dir} onChange={(e) => ctx.updateView((v) => void (v.sort!.dir = e.target.value as 'asc' | 'desc'))}>
            <option value="asc">{t('aufsteigend')}</option>
            <option value="desc">{t('absteigend')}</option>
          </select>
        )}
      </div>
    </div>
  )
}

function RowEditor({ ctx, rowId }: { ctx: Ctx; rowId: string }) {
  const row = ctx.db.rows.find((r) => r.id === rowId)
  if (!row) return null
  return (
    <div className="pop-form wide">
      {ctx.db.properties.map((p) => (
        <div key={p.id} className="row-field">
          <span className="row-label">
            <span className="prop-icon"><Icon name={TYPE_ICON[p.type]} /></span> {p.name}
          </span>
          <CellView ctx={ctx} row={row} prop={p} />
        </div>
      ))}
      {ctx.editable && (
        <button
          className="pop-danger"
          onClick={() => {
            ctx.update((d) => void (d.rows = d.rows.filter((x) => x.id !== rowId)))
            ctx.close()
          }}
        >
          {t('Eintrag löschen')}
        </button>
      )}
    </div>
  )
}

/** Notion-style database block: rows + typed properties + table/board/calendar/chart views. */
export const Database = Node.create({
  name: 'database',
  group: 'block',
  atom: true,
  draggable: true,
  addAttributes() {
    const d = emptyDatabase()
    const keys = ['id', 'title', 'properties', 'rows', 'views'] as const
    return Object.fromEntries(keys.map((k) => [k, { default: d[k], rendered: false }]))
  },
  parseHTML() {
    return [{ tag: 'div[data-database]', getAttrs: (el) => JSON.parse((el as HTMLElement).dataset.database ?? '{}') }]
  },
  renderHTML({ HTMLAttributes, node }) {
    return ['div', mergeAttributes(HTMLAttributes, { 'data-database': JSON.stringify(node.attrs) })]
  },
  addNodeView() {
    return ReactNodeViewRenderer(DatabaseView, { stopEvent: () => true })
  },
})

