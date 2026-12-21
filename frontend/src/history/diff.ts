/** Readable comparison of two versions of a note: which words were removed and which were added. */
import type { Doc } from '../editor/doc'
import type { DbAttrs } from '../editor/database/types'
import { displayValue } from '../editor/database/model'
import { t } from '../i18n'

type Node = { type?: string; text?: string; attrs?: Record<string, unknown>; content?: Node[] }

export type Op = 'same' | 'del' | 'add'
export interface Part {
  op: Op
  text: string
}
/** One paragraph of the comparison, or a run of unchanged ones that is folded away. */
export type Row = { kind: 'line'; parts: Part[] } | { kind: 'skip'; lines: string[] }

// ---- text of a note, one entry per paragraph ----------------------------------------

function inline(n: Node): string {
  if (n.type === 'text') return n.text ?? ''
  if (n.type === 'hardBreak') return ' '
  if (n.type === 'inlineMath') return `$${n.attrs?.latex ?? ''}$`
  return (n.content ?? []).map(inline).join('')
}

export function docLines(doc: Doc): string[] {
  const out: string[] = []
  const walk = (n: Node, prefix: string) => {
    const a = n.attrs ?? {}
    const children = (p: string, rest = p) => (n.content ?? []).forEach((c, i) => walk(c, i ? rest : p))
    switch (n.type) {
      case 'heading': return void out.push('#'.repeat(Number(a.level) || 1) + ' ' + inline(n))
      case 'paragraph': case 'detailsSummary': return void out.push(prefix + inline(n))
      case 'codeBlock': return inline(n).split('\n').forEach((l) => out.push(prefix + l))
      case 'listItem': return children(prefix + '• ', prefix + '  ')
      case 'taskItem': return children(prefix + (a.checked ? '☑ ' : '☐ '), prefix + '  ')
      case 'tableRow': return void out.push(prefix + (n.content ?? []).map((c) => (c.content ?? []).map(inline).join(' ')).join(' | '))
      case 'image': return void out.push(`${prefix}[${t('Bild')}${a.alt ? ': ' + a.alt : ''}]`)
      case 'pageLink': return void out.push(`${prefix}[[${a.title ?? ''}]]`)
      case 'blockMath': return void out.push(`${prefix}$$${a.latex ?? ''}$$`)
      case 'mermaid': return String(a.code ?? '').split('\n').forEach((l) => out.push(prefix + l))
      case 'horizontalRule': return void out.push('———')
      case 'database': {
        const db = a as unknown as DbAttrs
        out.push(`${prefix}[${t('Datenbank')}: ${db.title ?? ''}]`)
        const props = Array.isArray(db.properties) ? db.properties : []
        for (const r of Array.isArray(db.rows) ? db.rows : []) out.push('  ' + props.map((p) => displayValue(db, r, p)).join(' | '))
        return
      }
      default: return children(prefix)
    }
  }
  walk(doc as Node, '')
  return out
}

export const docPlainText = (doc: Doc) => docLines(doc).join('\n')

// ---- comparing ------------------------------------------------------------------------

/** Shortest edit script (Myers). Gives up on texts that have next to nothing in common. */
function diff(a: string[], b: string[], maxEdits: number): { op: Op; item: string }[] {
  let head = 0
  while (head < a.length && head < b.length && a[head] === b[head]) head++
  let tail = 0
  while (tail < a.length - head && tail < b.length - head && a[a.length - 1 - tail] === b[b.length - 1 - tail]) tail++
  const x = a.slice(head, a.length - tail)
  const y = b.slice(head, b.length - tail)
  const same = (items: string[]) => items.map((item) => ({ op: 'same' as Op, item }))
  return [...same(a.slice(0, head)), ...middle(x, y, maxEdits), ...same(a.slice(a.length - tail))]
}

function middle(a: string[], b: string[], maxEdits: number): { op: Op; item: string }[] {
  const all = () => [...a.map((item) => ({ op: 'del' as Op, item })), ...b.map((item) => ({ op: 'add' as Op, item }))]
  if (!a.length || !b.length) return all()
  const limit = Math.min(a.length + b.length, maxEdits)
  const off = limit + 1
  const v = new Int32Array(2 * limit + 3)
  const trace: Int32Array[] = []
  for (let d = 0; d <= limit; d++) {
    trace.push(v.slice(off - d - 1, off + d + 2)) // only this part is in use so far
    for (let k = -d; k <= d; k += 2) {
      let i = k === -d || (k !== d && v[off + k - 1] < v[off + k + 1]) ? v[off + k + 1] : v[off + k - 1] + 1
      while (i < a.length && i - k < b.length && a[i] === b[i - k]) i++
      v[off + k] = i
      if (i >= a.length && i - k >= b.length) return backtrack(a, b, trace)
    }
  }
  return all()
}

function backtrack(a: string[], b: string[], trace: Int32Array[]) {
  const out: { op: Op; item: string }[] = []
  let i = a.length
  let j = b.length
  for (let d = trace.length - 1; d >= 0; d--) {
    const v = (k: number) => trace[d][k + d + 1]
    const k = i - j
    const from = k === -d || (k !== d && v(k - 1) < v(k + 1)) ? k + 1 : k - 1
    const i0 = d === 0 ? 0 : v(from)
    const j0 = d === 0 ? 0 : i0 - from
    while (i > i0 && j > j0 && a[i - 1] === b[j - 1]) {
      out.push({ op: 'same', item: a[--i] })
      j--
    }
    if (d === 0) break
    if (from === k + 1) out.push({ op: 'add', item: b[--j] })
    else out.push({ op: 'del', item: a[--i] })
  }
  return out.reverse()
}

const words = (lines: string[]) => lines.join('\n').match(/\n|[^\S\n]+|[\p{L}\p{N}_]+|[^\s\p{L}\p{N}_]/gu) ?? []

/** Changed paragraphs word by word, or as a whole if they are really different texts. */
function changed(del: string[], add: string[]): Row[] {
  const whole = (lines: string[], op: Op): Row[] => lines.map((text) => ({ kind: 'line', parts: [{ op, text }] }))
  if (!del.length || !add.length) return [...whole(del, 'del'), ...whole(add, 'add')]
  const ops = diff(words(del), words(add), 1500)
  const size = (op?: Op) => ops.reduce((n, o) => (!op || o.op === op ? n + o.item.trim().length : n), 0)
  if (size('same') * 3 < size()) return [...whole(del, 'del'), ...whole(add, 'add')]
  const rows: Row[] = [{ kind: 'line', parts: [] }]
  for (const { op, item } of ops) {
    const row = rows[rows.length - 1] as { kind: 'line'; parts: Part[] }
    if (item === '\n') rows.push({ kind: 'line', parts: [] })
    else if (row.parts.length && row.parts[row.parts.length - 1].op === op) row.parts[row.parts.length - 1].text += item
    else row.parts.push({ op, text: item })
  }
  return rows.filter((r) => r.kind === 'line' && r.parts.some((p) => p.text.trim()))
}

const CONTEXT = 2 // unchanged paragraphs shown around a change

export function compare(before: Doc, after: Doc): { rows: Row[]; added: number; removed: number } {
  const ops = diff(docLines(before), docLines(after), 2500)
  const rows: Row[] = []
  for (let i = 0; i < ops.length; ) {
    let j = i
    if (ops[i].op === 'same') {
      while (j < ops.length && ops[j].op === 'same') j++
      const lines = ops.slice(i, j).map((o) => o.item)
      const top = i === 0 ? 0 : CONTEXT
      const bottom = j === ops.length ? 0 : CONTEXT
      const show = (part: string[]) => part.filter((l) => l.trim()).forEach((text) => rows.push({ kind: 'line', parts: [{ op: 'same', text }] }))
      if (lines.length > top + bottom + 1) {
        show(lines.slice(0, top))
        rows.push({ kind: 'skip', lines: lines.slice(top, lines.length - bottom) })
        show(lines.slice(lines.length - bottom))
      } else show(lines)
    } else {
      const del: string[] = []
      const add: string[] = []
      for (; j < ops.length && ops[j].op !== 'same'; j++) (ops[j].op === 'del' ? del : add).push(ops[j].item)
      rows.push(...changed(del, add))
    }
    i = j
  }
  let added = 0
  let removed = 0
  for (const r of rows)
    if (r.kind === 'line')
      for (const p of r.parts) {
        const n = p.text.match(/[\p{L}\p{N}]+/gu)?.length ?? 0
        if (p.op === 'add') added += n
        if (p.op === 'del') removed += n
      }
  return { rows, added, removed }
}
