import katex from 'katex'
import type { Mask } from '../api'
import { detectLanguage, lowlight } from '../editor/CodeBlock'
import { displayValue, normalize, visibleRows } from '../editor/database/model'
import { katexOptions } from '../editor/katexOptions'
import { t } from '../i18n'

/**
 * A note as plain HTML for reading: published pages and the small previews on a canvas.
 *
 * Every tag and attribute is written here; from the note come only text (always escaped), checked link
 * addresses and what the resolver hands out. So nothing in a note, whoever wrote it, can become code.
 */
export interface Resolver {
  /** Address to show an image from, or null if it is not included. */
  image: (src: string) => string | null
  /** The same for a drawn diagram. */
  diagram: (code: string) => string | null
  /** Page of a linked note, or null to show only the words of the link. */
  link: (title: string) => string | null
  /** Page of a subpage block, or null to leave it out. */
  subpage: (id: number) => { href: string; title: string } | null
  /** Flashcards as questions that fold out. */
  cards: boolean
}

export interface Block {
  type?: string
  text?: string
  attrs?: Record<string, unknown>
  marks?: { type: string; attrs?: Record<string, unknown> }[]
  content?: Block[]
}

export const esc = (s: unknown) =>
  String(s ?? '').replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;').replace(/'/g, '&#39;')

/** A link that may be followed from a page, or null. */
export function safeHref(href: unknown): string | null {
  if (typeof href !== 'string' || !/^(https?:\/\/|mailto:)/i.test(href.trim())) return null
  try {
    return new URL(href.trim()).href
  } catch {
    return null
  }
}

const anchor = (href: string, inner: string) => `<a href="${esc(href)}" target="_blank" rel="noopener noreferrer">${inner}</a>`
const childrenOf = (n: Block): Block[] => (Array.isArray(n?.content) ? n.content : [])
const TAGS = new Map([['bold', 'strong'], ['italic', 'em'], ['underline', 'u'], ['strike', 's'], ['code', 'code'], ['highlight', 'mark']])

// ---- text of one block ----------------------------------------------------------------

/** One character, or something in the line that is not text (then `html` is set). */
interface Unit {
  char: string
  node: Block
  html?: string
}

/** For finding `>>`, `{{` and `[[`: inline code is never syntax. */
const textOf = (units: Unit[]) => units.map((u) => (u.node.marks?.some((m) => m.type === 'code') ? '\u0000' : u.char)).join('')

function unitsOf(block: Block): Unit[] {
  const out: Unit[] = []
  for (const n of childrenOf(block)) {
    if (n.type === 'text') for (const char of (n.text ?? '').split('')) out.push({ char, node: n })
    else if (n.type === 'hardBreak') out.push({ char: '\n', node: n, html: '<br>' })
    else if (n.type === 'inlineMath') out.push({ char: '\ufffc', node: n, html: formula(n, false) })
  }
  return out
}

function formula(n: Block, displayMode: boolean) {
  const latex = String(n.attrs?.latex ?? '')
  try {
    return katex.renderToString(latex, { ...katexOptions, displayMode })
  } catch {
    return `<code>${esc(latex)}</code>`
  }
}

function plainRun(units: Unit[]): string {
  let out = ''
  for (let i = 0; i < units.length; ) {
    const { node, html } = units[i]
    if (html !== undefined) {
      out += html
      i++
      continue
    }
    let text = ''
    while (i < units.length && units[i].node === node && units[i].html === undefined) text += units[i++].char
    let piece = esc(text)
    for (const m of Array.isArray(node.marks) ? node.marks : []) {
      const href = m.type === 'link' ? safeHref(m.attrs?.href) : null
      const tag = TAGS.get(m.type)
      if (href) piece = anchor(href, piece)
      else if (tag) piece = `<${tag}>${piece}</${tag}>`
    }
    out += piece
  }
  return out
}

/** Text with [[links]] and {{gaps}}. `gap` decides what is shown for a gap. */
function run(units: Unit[], r: Resolver, gap: (html: string) => string = (h) => h): string {
  const text = textOf(units)
  let out = ''
  let last = 0
  for (const m of text.matchAll(/\[\[([^\]\n]+?)\]\]|\{\{([^}\n]+?)\}\}/g)) {
    const from = m.index, to = from + m[0].length
    out += plainRun(units.slice(last, from))
    last = to
    if (m[2] !== undefined) {
      out += gap(run(units.slice(from + 2, to - 2), r))
      continue
    }
    const bar = m[1].indexOf('|')
    const inner = plainRun(units.slice(from + 2 + (bar >= 0 ? bar + 1 : 0), to - 2))
    const href = r.link(m[1].split(/[|#]/)[0].trim())
    out += href ? `<a href="${esc(href)}">${inner}</a>` : inner
  }
  return out + plainRun(units.slice(last))
}

/** Same rule as in the editor and the server: a space before, a space or the end after it. */
function separator(text: string): { at: number; sep: string } | null {
  for (const sep of ['>>', '::'])
    for (let i = text.indexOf(sep); i !== -1; i = text.indexOf(sep, i + 1)) {
      const after = text[i + 2]
      if (i > 0 && text[i - 1] === ' ' && (after === undefined || after === ' ' || after === '\n')) return { at: i, sep }
    }
  return null
}

const fold = (question: string, answer: string) => `<details class="card"><summary>${question}</summary><div>${answer}</div></details>`

/** A line of text, which may be a flashcard. `list` is the list below it, if there is one. */
function line(block: Block, tag: string, r: Resolver, list: Block | null): { html: string; usedList: boolean } {
  const units = unitsOf(block)
  const text = textOf(units)
  const same = (html: string) => ({ html, usedList: false })
  if (/\{\{[^}\n]+?\}\}/.test(text)) {
    if (!r.cards) return same(`<${tag}>${run(units, r)}</${tag}>`)
    return same(fold(run(units, r, () => '<span class="gap">\u2003\u2003\u2003</span>'), run(units, r, (h) => `<mark>${h}</mark>`)))
  }
  const sep = separator(text)
  if (sep) {
    const front = units.slice(0, sep.at), back = units.slice(sep.at + 2)
    const answer = back.some((u) => u.char.trim())
    if (answer && r.cards) return same(fold(run(front, r), run(back, r)))
    if (answer) return same(`<${tag}><strong>${run(front, r)}</strong> – ${run(back, r)}</${tag}>`)
    if (sep.sep === '>>' && list) {
      if (r.cards) return { html: fold(run(front, r), blocks([list], r)), usedList: true }
      return same(`<${tag}><strong>${run(front, r)}</strong></${tag}>`)
    }
  }
  return same(`<${tag}>${run(units, r) || (tag === 'p' ? '<br>' : '')}</${tag}>`)
}

// ---- blocks ---------------------------------------------------------------------------

const CALLOUT = new Map([['note', '✎'], ['tip', '✦'], ['info', 'i'], ['warning', '!'], ['important', '★']])

export function renderDoc(doc: Block, r: Resolver): string {
  return blocks(childrenOf(doc), r)
}

function blocks(nodes: Block[], r: Resolver): string {
  let out = ''
  for (let i = 0; i < nodes.length; i++) {
    const n = nodes[i]
    if (n?.type === 'paragraph' || n?.type === 'heading') {
      const level = Math.min(6, Math.max(1, Number(n.attrs?.level) || 1)) + 1 // h1 is the title of the note
      const next = nodes[i + 1]
      const { html, usedList } = line(n, n.type === 'heading' ? `h${Math.min(6, level)}` : 'p', r, /List$/.test(next?.type ?? '') ? next : null)
      out += html
      if (usedList) i++
    } else if (n) out += block(n, r)
  }
  return out
}

function block(n: Block, r: Resolver): string {
  const inner = () => blocks(childrenOf(n), r)
  const a = n.attrs ?? {}
  switch (n.type) {
    case 'bulletList':
      return `<ul>${inner()}</ul>`
    case 'orderedList':
      return `<ol start="${Math.trunc(Number(a.start)) || 1}">${inner()}</ol>`
    case 'taskList':
      return `<ul class="tasks">${inner()}</ul>`
    case 'listItem':
      return `<li>${inner()}</li>`
    case 'taskItem':
      return `<li class="${a.checked === true ? 'done' : 'open'}"><span class="box" role="img" aria-label="${a.checked === true ? esc(t('erledigt')) : esc(t('offen'))}">${a.checked === true ? '✓' : ''}</span><div>${inner()}</div></li>`
    case 'blockquote':
      return `<blockquote>${inner()}</blockquote>`
    case 'codeBlock':
      return code(childrenOf(n).map((c) => c.text ?? '').join(''), a.language)
    case 'horizontalRule':
      return '<hr>'
    case 'blockMath':
      return `<div class="scroll">${formula(n, true)}</div>`
    case 'image':
      return image(a, r)
    case 'mermaid':
      return diagram(String(a.code ?? ''), r)
    case 'callout': {
      const kind = CALLOUT.has(String(a.kind)) ? String(a.kind) : 'note'
      return `<div class="callout ${kind}"><span aria-hidden="true">${CALLOUT.get(kind)}</span><div>${inner()}</div></div>`
    }
    case 'details':
      return `<details class="toggle">${inner()}</details>`
    case 'detailsSummary':
      return `<summary>${run(unitsOf(n), r)}</summary>`
    case 'detailsContent':
      return `<div>${inner()}</div>`
    case 'table':
      return `<div class="scroll"><table>${inner()}</table></div>`
    case 'tableRow':
      return `<tr>${inner()}</tr>`
    case 'tableHeader':
    case 'tableCell': {
      const span = (key: string) => (Number(a[key]) > 1 ? ` ${key}="${Math.min(100, Math.trunc(Number(a[key])))}"` : '')
      const tag = n.type === 'tableHeader' ? 'th' : 'td'
      return `<${tag}${span('colspan')}${span('rowspan')}>${inner()}</${tag}>`
    }
    case 'database':
      return database(a)
    case 'pageLink': {
      const page = r.subpage(Number(a.noteId))
      return page ? `<p class="subpage"><a href="${esc(page.href)}">${esc(page.title)}</a></p>` : ''
    }
    default:
      return inner() // a block of a newer version: at least its text
  }
}

interface Highlighted {
  type: string
  value?: string
  properties?: { className?: string[] }
  children?: Highlighted[]
}

function code(text: string, language: unknown): string {
  const known = typeof language === 'string' && lowlight.registered(language) ? language : language ? null : detectLanguage(text)
  const html = (n: Highlighted): string =>
    n.type === 'text' ? esc(n.value) : n.type === 'element' ? `<span class="${esc((n.properties?.className ?? []).join(' '))}">${(n.children ?? []).map(html).join('')}</span>` : (n.children ?? []).map(html).join('')
  return `<pre><code>${known ? html(lowlight.highlight(known, text) as unknown as Highlighted) : esc(text)}</code></pre>`
}

function image(a: Record<string, unknown>, r: Resolver): string {
  const src = String(a.src ?? '')
  const alt = String(a.alt ?? '').trim()
  const shown = r.image(src)
  if (!shown) {
    const href = safeHref(src)
    return `<p class="missing">${href ? anchor(href, esc(alt || t('Bild im Internet'))) : esc(alt || t('Bild nicht enthalten'))}</p>`
  }
  const img = `<img src="${esc(shown)}" alt="${esc(alt)}">`
  const masks = Array.isArray(a.occlusions) ? (a.occlusions as Mask[]) : []
  if (!masks.length || !r.cards) return `<p class="image">${img}</p>`
  const part = (v: unknown) => `${(Math.min(1, Math.max(0, Number(v) || 0)) * 100).toFixed(2)}%`
  const boxes = masks.map((m) => `<i style="left:${part(m?.x)};top:${part(m?.y)};width:${part(m?.w)};height:${part(m?.h)}"></i>`).join('')
  return `<details class="covered"><summary><span class="pic">${img}${boxes}</span><span class="hint">${esc(t('Antippen zum Aufdecken'))}</span></summary></details>`
}

function diagram(source: string, r: Resolver): string {
  if (!source.trim()) return ''
  const shown = r.diagram(source)
  return shown ? `<p class="diagram"><img src="${esc(shown)}" alt="${esc(t('Diagramm'))}"></p>` : `<pre><code>${esc(source)}</code></pre>`
}

/** Only the rows and in the order that the first view shows, whatever kind of view it is. */
function database(attrs: Record<string, unknown>): string {
  const db = normalize(attrs)
  const rows = db.views[0] ? visibleRows(db, db.views[0]) : db.rows
  const cell = (row: (typeof rows)[number], p: (typeof db.properties)[number]) => {
    const text = displayValue(db, row, p)
    if (p.type === 'checkbox') return row.cells[p.id] === true ? '✓' : ''
    const href = p.type === 'url' ? safeHref(text) : null
    return href ? anchor(href, esc(text)) : esc(text)
  }
  const head = db.properties.map((p) => `<th>${esc(p.name)}</th>`).join('')
  const body = rows.map((row) => `<tr>${db.properties.map((p) => `<td>${cell(row, p)}</td>`).join('')}</tr>`).join('')
  return `${db.title ? `<h3>${esc(db.title)}</h3>` : ''}<div class="scroll"><table><tr>${head}</tr>${body}</table></div>`
}
