/** Step-by-step summary of a note: marked passages, the most important of those, a short summary on top. */
import type { Doc } from '../editor/doc'

type Mark = { type: string }
type Node = { type?: string; text?: string; attrs?: Record<string, unknown>; marks?: Mark[]; content?: Node[] }

/** A block with something marked in it. */
export interface Passage {
  kind: 'heading' | 'text'
  /** the marked pieces, in order */
  parts: string[]
  /** the whole block, to find it in the note */
  block: string
  heading: string
}

const inline = (n: Node): string =>
  n.type === 'text' ? (n.text ?? '') : n.type === 'hardBreak' ? ' ' : n.type === 'inlineMath' ? `$${n.attrs?.latex ?? ''}$` : (n.content ?? []).map(inline).join('')
/** [[Zelle|Zellen]] reads as "Zellen" */
const readable = (s: string) => s.replace(/\[\[(?:[^\]\n]*\|)?([^\]\n]*)\]\]/g, '$1')

/** Marked = highlighted (==so== in Markdown); most important = highlighted and bold (==**so**==). */
export function passages(doc: Doc, best: boolean): Passage[] {
  const out: Passage[] = []
  let heading = ''
  let shown = '' // the heading that is already in the list
  const walk = (n: Node) => {
    if (n.type === 'callout' && n.attrs?.kind === 'summary') return
    const kids = n.content ?? []
    if (n.type !== 'codeBlock' && kids.some((c) => c.type === 'text')) {
      const parts: string[] = []
      let open = false
      for (const c of kids) {
        const has = (m: string) => !!c.marks?.some((x) => x.type === m)
        const hit = has('highlight') && (!best || has('bold'))
        if (hit && open) parts[parts.length - 1] += inline(c)
        else if (hit) parts.push(inline(c))
        open = hit
      }
      const block = inline(n)
      const found = parts.map((p) => readable(p).trim()).filter(Boolean)
      if (n.type === 'heading') heading = readable(block).trim()
      if (!found.length) return
      if (n.type !== 'heading' && heading && heading !== shown) out.push({ kind: 'heading', parts: [heading], block: heading, heading })
      shown = heading
      out.push({ kind: n.type === 'heading' ? 'heading' : 'text', parts: found, block, heading: n.type === 'heading' ? '' : heading })
      return
    }
    if (n.type === 'heading') heading = readable(inline(n)).trim()
    kids.forEach(walk)
  }
  walk(doc as Node)
  return out
}

/** Text of the box "> [!summary]" of the note, null if there is none. */
export function summaryOf(doc: Doc): string | null {
  const box = ((doc as Node).content ?? []).find((n) => n.type === 'callout' && n.attrs?.kind === 'summary')
  return box ? (box.content ?? []).map((b) => (b.content ?? []).map((c) => (c.type === 'text' ? inline(c) : readable(inline(c)))).join('')).join('\n').trim() : null
}
