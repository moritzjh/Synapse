import { t } from '../../i18n'

export type PropType =
  | 'title'
  | 'text'
  | 'number'
  | 'select'
  | 'multi_select'
  | 'status'
  | 'date'
  | 'checkbox'
  | 'url'
  | 'formula'

/** Option colours map to the categorical chart palette (CSS --series-N). */
export const COLORS = ['gray', 'blue', 'orange', 'aqua', 'yellow', 'magenta', 'green', 'violet', 'red'] as const
export type Color = (typeof COLORS)[number]

export interface Option {
  id: string
  name: string
  color: Color
}

export interface Property {
  id: string
  name: string
  type: PropType
  options?: Option[]
  formula?: string
}

export type Cell = string | number | boolean | string[] | null

export interface Row {
  id: string
  cells: Record<string, Cell>
}

export type FilterOp = 'contains' | 'not_contains' | 'is' | 'is_not' | 'gt' | 'lt' | 'empty' | 'not_empty' | 'checked' | 'unchecked'

export interface Filter {
  prop: string
  op: FilterOp
  value?: string
}

export interface ChartConfig {
  kind: 'bar' | 'line' | 'donut'
  x: string
  y?: string // number/formula property; absent = count
  agg: 'count' | 'sum' | 'avg'
}

export interface View {
  id: string
  name: string
  type: 'table' | 'board' | 'calendar' | 'chart'
  filters: Filter[]
  sort?: { prop: string; dir: 'asc' | 'desc' }
  /** board: the select or status property whose options are the columns */
  groupBy?: string
  /** calendar: the date property */
  dateBy?: string
  chart?: ChartConfig
}

export interface DbAttrs {
  id: string
  title: string
  properties: Property[]
  rows: Row[]
  views: View[]
}

export const TYPE_LABEL: Record<PropType, string> = {
  title: t('Titel'),
  text: t('Text'),
  number: t('Zahl'),
  select: t('Auswahl'),
  multi_select: t('Mehrfachauswahl'),
  status: t('Status'),
  date: t('Datum'),
  checkbox: t('Checkbox'),
  url: t('Link'),
  formula: t('Formel'),
}

export const TYPE_ICON = {
  title: 'title',
  text: 'text',
  number: 'hash',
  select: 'select',
  multi_select: 'multi',
  status: 'status',
  date: 'calendar',
  checkbox: 'check',
  url: 'link',
  formula: 'formula',
} as const satisfies Record<PropType, string>
