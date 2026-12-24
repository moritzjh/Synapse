import { isoDay } from '../../components/daily'
import { uid } from '../doc'
import { lang, t } from '../../i18n'
import { compile, evaluate, FormulaError, show, type Value } from './formula'
import { COLORS, type Cell, type DbAttrs, type Filter, type FilterOp, type Option, type Property, type PropType, type Row, type View } from './types'

export function optionName(prop: Property, id: unknown) {
  return prop.options?.find((o) => o.id === id)?.name ?? ''
}

/** Value of a cell as the formula language sees it. */
export function cellValue(db: DbAttrs, row: Row, prop: Property, depth = 0): Value {
  const c = row.cells[prop.id] ?? null
  switch (prop.type) {
    case 'number':
      return typeof c === 'number' ? c : null
    case 'checkbox':
      return c === true
    case 'select':
    case 'status':
      return c ? optionName(prop, c) || null : null
    case 'multi_select':
      return Array.isArray(c) ? c.map((id) => optionName(prop, id)).filter(Boolean) : []
    case 'date': {
      const d = typeof c === 'string' && c ? new Date(c + (c.length === 10 ? 'T00:00' : '')) : null
      return d && isNaN(d.getTime()) ? null : d
    }
    case 'formula':
      return formulaValue(db, row, prop, depth)
    default:
      return typeof c === 'string' ? c : c === null ? '' : String(c)
  }
}

const compiled = new Map<string, ReturnType<typeof compile> | FormulaError>()

export function formulaValue(db: DbAttrs, row: Row, prop: Property, depth = 0): Value {
  if (depth > 8) throw new FormulaError(t('Formeln verweisen im Kreis'))
  const src = prop.formula ?? ''
  if (!src.trim()) return null
  let ast = compiled.get(src)
  if (!ast) {
    try {
      ast = compile(src)
    } catch (e) {
      ast = e instanceof FormulaError ? e : new FormulaError(String(e))
    }
    compiled.set(src, ast)
  }
  if (ast instanceof FormulaError) throw ast
  return evaluate(ast, (name) => {
    const p = db.properties.find((x) => x.name === name)
    if (!p) throw new FormulaError(t('Eigenschaft „{name}“ gibt es nicht', { name }))
    return cellValue(db, row, p, depth + 1)
  })
}

/** Safe display text of any cell (formula errors show as ⚠). */
export function displayValue(db: DbAttrs, row: Row, prop: Property): string {
  try {
    return show(cellValue(db, row, prop))
  } catch (e) {
    return '⚠ ' + (e as Error).message
  }
}

export function numericValue(db: DbAttrs, row: Row, prop: Property): number | null {
  try {
    const v = cellValue(db, row, prop)
    const n = typeof v === 'number' ? v : typeof v === 'boolean' ? (v ? 1 : 0) : NaN
    return isNaN(n) ? null : n
  } catch {
    return null
  }
}

// ---- filters & sorting ----------------------------------------------------------

export const FILTER_OPS: Record<PropType, FilterOp[]> = {
  title: ['contains', 'not_contains', 'is', 'empty', 'not_empty'],
  text: ['contains', 'not_contains', 'is', 'empty', 'not_empty'],
  url: ['contains', 'empty', 'not_empty'],
  number: ['is', 'is_not', 'gt', 'lt', 'empty', 'not_empty'],
  formula: ['contains', 'is', 'gt', 'lt', 'empty', 'not_empty'],
  select: ['is', 'is_not', 'empty', 'not_empty'],
  status: ['is', 'is_not', 'empty', 'not_empty'],
  multi_select: ['contains', 'not_contains', 'empty', 'not_empty'],
  date: ['is', 'gt', 'lt', 'empty', 'not_empty'],
  checkbox: ['checked', 'unchecked'],
}

export const OP_LABEL: Record<FilterOp, string> = {
  contains: t('enthält'),
  not_contains: t('enthält nicht'),
  is: t('ist'),
  is_not: t('ist nicht'),
  gt: t('größer / nach'),
  lt: t('kleiner / vor'),
  empty: t('ist leer'),
  not_empty: t('ist nicht leer'),
  checked: t('ist angehakt'),
  unchecked: t('ist nicht angehakt'),
}

function matches(db: DbAttrs, row: Row, f: Filter): boolean {
  const prop = db.properties.find((p) => p.id === f.prop)
  if (!prop) return true
  let v: Value
  try {
    v = cellValue(db, row, prop)
  } catch {
    return false
  }
  const text = show(v).toLowerCase()
  const want = (f.value ?? '').toLowerCase()
  // of a date only the day counts, for "after" and "before", too
  const n = typeof v === 'number' ? v : v instanceof Date ? new Date(v).setHours(0, 0, 0, 0) : parseFloat(text)
  const wn = prop.type === 'date' ? new Date((f.value ?? '') + 'T00:00').getTime() : parseFloat(want)
  const empty = v === null || text === '' || (Array.isArray(v) && v.length === 0)
  switch (f.op) {
    case 'contains': return Array.isArray(v) ? v.some((x) => show(x).toLowerCase() === want) : text.includes(want)
    case 'not_contains': return Array.isArray(v) ? !v.some((x) => show(x).toLowerCase() === want) : !text.includes(want)
    case 'is': return prop.type === 'date' ? n === wn : text === want || (typeof v === 'number' && n === wn)
    case 'is_not': return text !== want && !(typeof v === 'number' && n === wn)
    case 'gt': return !isNaN(n) && n > wn
    case 'lt': return !isNaN(n) && n < wn
    case 'empty': return empty
    case 'not_empty': return !empty
    case 'checked': return v === true
    case 'unchecked': return v !== true
  }
}

export function visibleRows(db: DbAttrs, view: View): Row[] {
  let rows = db.rows.filter((r) => view.filters.every((f) => matches(db, r, f)))
  const sort = view.sort
  const prop = sort && db.properties.find((p) => p.id === sort.prop)
  if (sort && prop) {
    const key = (r: Row): number | string => {
      try {
        const v = cellValue(db, r, prop)
        if (prop.type === 'select' || prop.type === 'status')
          return prop.options!.findIndex((o) => o.id === r.cells[prop.id]) // option order, like Notion
        if (typeof v === 'number') return v
        if (v instanceof Date) return v.getTime()
        if (typeof v === 'boolean') return v ? 1 : 0
        return show(v).toLowerCase()
      } catch {
        return ''
      }
    }
    rows = [...rows].sort((a, b) => {
      const x = key(a), y = key(b)
      const c = typeof x === 'number' && typeof y === 'number' ? x - y : String(x).localeCompare(String(y), lang)
      return sort.dir === 'asc' ? c : -c
    })
  }
  return rows
}

/**
 * The block as the views expect it. Files can be written by other programs, and a missing or odd part
 * must not take the whole note down. Returns the same object if all is well.
 */
export function normalize(attrs: Record<string, unknown>): DbAttrs {
  const db = attrs as unknown as DbAttrs
  const items = <T,>(v: unknown, ok: (x: T) => boolean): T[] => {
    if (!Array.isArray(v)) return []
    return v.every((x) => x && typeof x === 'object' && ok(x)) ? v : v.filter((x) => x && typeof x === 'object' && ok(x))
  }
  const properties = items<Property>(db.properties, (p) => typeof p.id === 'string' && typeof p.type === 'string' && (!p.options || Array.isArray(p.options)))
  const rows = items<Row>(db.rows, (r) => typeof r.id === 'string' && !!r.cells && typeof r.cells === 'object')
  const views = items<View>(db.views, (v) => typeof v.id === 'string' && Array.isArray(v.filters))
  if (properties.length && views.length && properties === db.properties && rows === db.rows && views === db.views) return db
  return {
    ...db,
    title: typeof db.title === 'string' ? db.title : '',
    properties: properties.length ? properties : [newProperty('title', t('Name'))],
    rows,
    views: views.length ? views : [{ id: 'table', name: VIEW_NAME.table, type: 'table', filters: [] }],
  }
}

// ---- construction ---------------------------------------------------------------

export function newProperty(type: PropType, name: string): Property {
  const p: Property = { id: uid(), name, type }
  if (type === 'status')
    p.options = [
      { id: uid(), name: t('Offen'), color: 'gray' },
      { id: uid(), name: t('In Arbeit'), color: 'blue' },
      { id: uid(), name: t('Erledigt'), color: 'green' },
    ]
  else if (type === 'select' || type === 'multi_select') p.options = []
  else if (type === 'formula') p.formula = ''
  return p
}

const isDay = (s: string) => /^\d{4}-\d\d-\d\d$/.test(s) && !isNaN(Date.parse(s))
/** The entry as another type; what does not fit stays as it is, so that it is there again when the type is changed back. */
function converted(text: string, raw: Cell, type: PropType, p: Property): Cell {
  if (!text) return raw
  const option = (name: string) => {
    let o = p.options!.find((x) => x.name === name)
    if (!o) p.options!.push((o = { id: uid(), name, color: COLORS[p.options!.length % COLORS.length] }))
    return o.id
  }
  switch (type) {
    case 'text': case 'url': return text
    case 'select': case 'status': return option(text)
    case 'multi_select': return [...new Set(text.split(',').map((x) => x.trim()).filter(Boolean))].map(option)
    case 'number': {
      const n = Number(text.replace(',', '.'))
      return !text.trim() || isNaN(n) ? text : n
    }
    case 'date': {
      const [, d, m, y] = text.match(/^(\d{1,2})\.(\d{1,2})\.(\d{4})$/) ?? []
      const day = d ? `${y}-${m.padStart(2, '0')}-${d.padStart(2, '0')}` : text
      return isDay(day) ? day : text
    }
    case 'checkbox': return ['✓', 'x', 'true', 'ja', 'yes', '1'].includes(text.toLowerCase()) || text
    default: return raw
  }
}

/** Changes the type of a property and takes its entries along. */
export function changeType(db: DbAttrs, id: string, type: PropType) {
  const p = db.properties.find((x) => x.id === id)!
  if (type === p.type) return
  const picks = (ty: PropType) => ty === 'select' || ty === 'multi_select' || ty === 'status'
  const old: Property = { ...p, options: p.options && [...p.options] }
  if (picks(type) && !p.options?.length) p.options = newProperty(type, '').options
  if (type === 'formula') p.formula ??= ''
  p.type = type
  if (type === 'formula' || old.type === 'formula') return
  for (const r of db.rows) {
    const c = r.cells[id]
    if (c === undefined || c === null) continue
    const text = picks(old.type) ? (Array.isArray(c) ? c : [String(c)]).map((o) => optionName(old, o) || (Array.isArray(c) ? '' : String(c))).filter(Boolean).join(', ')
      : typeof c === 'boolean' ? (c ? '✓' : '') : String(c)
    // an id says nothing to anybody, so of a choice the name is kept
    r.cells[id] = converted(text, picks(old.type) ? text : c === false ? null : c, type, p)
  }
}

/** Formulas name the properties they use: they follow when one gets another name. */
export function renamed(formula: string, from: string, to: string): string {
  return formula.replace(/(\bprop\(\s*)(["'])((?:\\.|(?!\2).)*)\2(\s*\))/g, (all, a: string, q: string, name: string, z: string) =>
    name.replace(/\\(.)/g, '$1') === from ? a + q + to.replace(/[\\"']/g, '\\$&') + q + z : all)
}

export const VIEW_TYPES = ['table', 'board', 'calendar', 'chart'] as const
export const VIEW_NAME: Record<View['type'], string> = { table: t('Tabelle'), board: t('Board'), calendar: t('Kalender'), chart: t('Grafik') }

export function newView(type: View['type'], db: DbAttrs): View {
  const groupable = db.properties.find((p) => p.type === 'status' || p.type === 'select')
  return {
    id: uid(),
    name: VIEW_NAME[type],
    type,
    filters: [],
    groupBy: type === 'board' ? groupable?.id : undefined,
    dateBy: type === 'calendar' ? db.properties.find((p) => p.type === 'date')?.id : undefined,
    chart: type === 'chart' ? { kind: 'bar', x: groupable?.id ?? db.properties[0].id, agg: 'count' } : undefined,
  }
}

export function emptyDatabase(): DbAttrs {
  const title = newProperty('title', t('Name'))
  const db: DbAttrs = { id: uid(), title: t('Datenbank'), properties: [title], rows: [], views: [] }
  db.rows = [1, 2, 3].map(() => ({ id: uid(), cells: {} }))
  db.views = [newView('table', db)]
  return db
}

/** Task tracker template: status board, priorities, due dates, a countdown formula and a chart. */
export function taskTracker(): DbAttrs {
  const task = newProperty('title', t('Aufgabe'))
  const status = newProperty('status', t('Status'))
  const prio: Property = {
    id: uid(),
    name: t('Priorität'),
    type: 'select',
    options: [
      { id: uid(), name: t('Hoch'), color: 'red' },
      { id: uid(), name: t('Mittel'), color: 'yellow' },
      { id: uid(), name: t('Niedrig'), color: 'gray' },
    ],
  }
  const due = newProperty('date', t('Fällig'))
  const left: Property = {
    id: uid(),
    name: t('Tage übrig'),
    type: 'formula',
    // property / option names follow the (possibly translated) defaults above
    formula: `if(prop("${status.name}") == "${(status.options as Option[])[2].name}", "✓", if(empty(prop("${due.name}")), "", dateBetween(prop("${due.name}"), today(), "days")))`,
  }
  const o = (p: Property, i: number) => (p.options as Option[])[i].id
  const inDays = (d: number) => isoDay(new Date(Date.now() + d * 86_400_000))
  const rows: Row[] = [
    { id: uid(), cells: { [task.id]: t('Kapitel 1 zusammenfassen'), [status.id]: o(status, 2), [prio.id]: o(prio, 1), [due.id]: inDays(-2) } },
    { id: uid(), cells: { [task.id]: t('Karteikarten erstellen'), [status.id]: o(status, 1), [prio.id]: o(prio, 0), [due.id]: inDays(3) } },
    { id: uid(), cells: { [task.id]: t('Altklausur rechnen'), [status.id]: o(status, 0), [prio.id]: o(prio, 0), [due.id]: inDays(7) } },
  ]
  const db: DbAttrs = { id: uid(), title: t('Aufgaben'), properties: [task, status, prio, due, left], rows, views: [] }
  db.views = [
    newView('table', db),
    { ...newView('board', db), groupBy: status.id },
    newView('calendar', db),
    { ...newView('chart', db), name: t('Fortschritt'), chart: { kind: 'donut', x: status.id, agg: 'count' } },
  ]
  return db
}

export const emptyCell = (type: PropType): Cell => (type === 'multi_select' ? [] : type === 'checkbox' ? false : null)
