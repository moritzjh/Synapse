/**
 * Live edits from the AI chat: the model writes
 *
 *   <edit><find>exact text</find><replace>new text</replace></edit>
 *
 * blocks into its answer (see EDIT_RULES). Each block is applied to the
 * note's Markdown as soon as it is complete, while the rest still streams.
 */
import type { Editor } from '@tiptap/react'
import type { Doc } from '../editor/doc'

export interface EditBlock {
  find: string
  replace: string
}

const BLOCK = /<edit>\s*<find>([\s\S]*?)<\/find>\s*<replace>([\s\S]*?)<\/replace>\s*<\/edit>/g

/** Complete blocks so far, and whether an unfinished one is still streaming. */
export function parseEdits(text: string): { blocks: EditBlock[]; pending: boolean } {
  const blocks: EditBlock[] = []
  let last = 0
  for (const m of text.matchAll(BLOCK)) {
    blocks.push({ find: trimNewlines(m[1]), replace: trimNewlines(m[2]) })
    last = (m.index ?? 0) + m[0].length
  }
  return { blocks, pending: text.indexOf('<edit', last) >= 0 }
}

/** The answer for display: blocks become markers ⟦edit:n⟧, an unfinished block is cut off. */
export function displayText(text: string): string {
  let i = 0
  const shown = text.replace(BLOCK, () => `\n\n⟦edit:${i++}⟧\n\n`)
  const open = shown.lastIndexOf('<edit')
  return (open >= 0 ? shown.slice(0, open) + `\n\n⟦edit:…⟧` : shown).trim()
}

function trimNewlines(s: string) {
  return s.replace(/^\n+|\n+$/g, '')
}

const CARD_LINE = / (>>|::) |\{\{.+?\}\}| (>>|::)$/
const STRUCTURE = /^\s*([-*+] |\d+[.)] |#|\||>|```|\$\$)/

/**
 * Models write cards one per line, but in Markdown consecutive lines form one
 * paragraph – and only the first line would become a card. Give every card
 * line its own paragraph (list items, tables and code are left alone).
 */
export function separateCards(md: string): string {
  const lines = md.split('\n')
  const out: string[] = []
  let fence = false
  lines.forEach((line, i) => {
    if (/^\s*```/.test(line)) fence = !fence
    const prev = lines[i - 1]
    if (
      !fence && i > 0 && line.trim() && prev?.trim() &&
      !STRUCTURE.test(line) && !STRUCTURE.test(prev) &&
      (CARD_LINE.test(line) || CARD_LINE.test(prev))
    )
      out.push('')
    out.push(line)
  })
  return out.join('\n')
}

/** Applies one block to the Markdown; null if the text to replace is not in the note. */
export function applyEdit(md: string, block: EditBlock): string | null {
  const e = { find: block.find, replace: separateCards(block.replace) }
  if (!e.find.trim()) return md.replace(/\s*$/, '') + '\n\n' + e.replace.trim() + '\n'
  let at = md.indexOf(e.find)
  let len = e.find.length
  if (at < 0) {
    // models sometimes change whitespace or bullet markers: match runs of whitespace loosely
    const pattern = e.find
      .trim()
      .split(/\s+/)
      .map((w) => w.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'))
      .join('\\s+')
    const m = new RegExp(pattern).exec(md)
    if (!m) return null
    at = m.index
    len = m[0].length
  }
  return md.slice(0, at) + e.replace + md.slice(at + len)
}

/** Replaces the note's content, keeping the cursor where it was (not jumping to the end). */
export function replaceDoc(editor: Editor, doc: Doc) {
  const { $from } = editor.state.selection
  const next = editor.schema.nodeFromJSON(doc)
  // The block somebody is writing in stays as it is: Markdown has dropped the space at its end.
  const own = $from.depth ? $from.node(1) : null
  const text = own?.textContent.trimEnd()
  let at = $from.pos
  let block = -1
  if (own && text)
    next.forEach((n, _, i) => {
      if (n.type === own.type && n.textContent === text && (block < 0 || Math.abs(i - $from.index(0)) < Math.abs(block - $from.index(0)))) block = i
    })
  const blocks = Array.from({ length: next.childCount }, (_, i) => (own && i === block ? own : next.child(i)))
  if (block >= 0) at = $from.pos - $from.before(1) + blocks.slice(0, block).reduce((sum, n) => sum + n.nodeSize, 0)
  editor.commands.setContent({ ...doc, content: blocks.map((n) => n.toJSON()) }, { emitUpdate: true })
  editor.commands.setTextSelection(Math.max(1, Math.min(at, editor.state.doc.content.size - 1)))
}

const remote = (n: unknown) => {
  const { type, attrs } = (n ?? {}) as { type?: string; attrs?: { src?: unknown } }
  if (type !== 'image') return null
  const src = String(attrs?.src ?? '')
  try {
    // the browser decides: "/\\example.com" is an address, too
    const url = new URL(src, location.href)
    return url.protocol.startsWith('http') && (url.origin !== location.origin || /^\s*http/i.test(src)) ? src : null
  } catch {
    return null
  }
}

function remoteImages(node: unknown, found = new Set<string>()) {
  const src = remote(node)
  if (src !== null) found.add(src)
  const { content } = (node ?? {}) as { content?: unknown[] }
  content?.forEach((n) => remoteImages(n, found))
  return found
}

// What makes a Mermaid diagram load an address: image shapes, HTML other than <br>, styles, settings; and ways to disguise them.
const LOADS = /https?:|\/\/|\bimg\b|<\s*(?!br\b)[a-z/!?]|\burl\b|@import|%%\s*\{|\\|^---|(?:#|&#?)(?!(?:quot|amp|nbsp|35|34);)\w+;/im

function diagrams(node: unknown, found = new Set<string>()) {
  const { type, attrs, content } = (node ?? {}) as { type?: string; attrs?: { code?: unknown }; content?: unknown[] }
  if (type === 'mermaid') found.add(String(attrs?.code).trim())
  content?.forEach((n) => diagrams(n, found))
  return found
}

/**
 * What an AI wrote, without images from websites that were not in the note `before` or asked for by the person: a note
 * loads its images by itself, so a hidden instruction in a text could make the AI send what it has read to an address of
 * its choice. They become links, and a diagram that could do the same stays text.
 */
export function withoutNewImages(doc: Doc, before: unknown, asked = ''): Doc {
  const known = remoteImages(before)
  const drawn = diagrams(before)
  const clean = (node: unknown): unknown => {
    const src = remote(node)
    if (src !== null && !known.has(src) && !asked.includes(src)) {
      const alt = (node as { attrs?: { alt?: unknown } }).attrs?.alt
      return { type: 'paragraph', content: [{ type: 'text', text: String(alt || src), marks: [{ type: 'link', attrs: { href: src } }] }] }
    }
    const { type, attrs, content } = (node ?? {}) as { type?: string; attrs?: { code?: unknown }; content?: unknown[] }
    const code = type === 'mermaid' ? String(attrs?.code).trim() : ''
    if (LOADS.test(code.replace(/<<\w+>>/g, (word) => (/style|script/i.test(word) ? word : ''))) && !drawn.has(code)) return { type: 'codeBlock', attrs: { language: 'text' }, content: [{ type: 'text', text: code }] }
    return content ? { ...(node as object), content: content.map(clean) } : node
  }
  return clean(doc) as Doc
}

export async function markdownToDoc(markdown: string): Promise<Doc> {
  const res = await fetch('/api/markdown', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ markdown }) })
  if (!res.ok) throw new Error(await res.text())
  return (await res.json()).doc
}

/** Scrolls to the first block that contains `snippet` (without taking focus from the chat). */
export function revealText(editor: Editor, snippet: string) {
  const needle = snippet
    .replace(/[*_`#>[\]$]|\{\{|\}\}|^\s*[-+]\s+/gm, '')
    .split('\n')
    .map((l) => l.trim())
    .find((l) => l.length > 3)
    ?.slice(0, 40)
  if (!needle) return
  let found = -1
  editor.state.doc.descendants((node, pos) => {
    if (found >= 0) return false
    if (node.isTextblock && node.textContent.includes(needle)) {
      found = pos
      return false
    }
    return true
  })
  if (found < 0) return
  const dom = editor.view.nodeDOM(found)
  if (dom instanceof HTMLElement) {
    dom.scrollIntoView({ block: 'center', behavior: 'smooth' })
    dom.classList.add('ai-flash')
    setTimeout(() => dom.classList.remove('ai-flash'), 1600)
  }
}
