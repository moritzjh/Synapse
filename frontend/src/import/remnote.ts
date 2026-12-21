/**
 * RemNote imports.
 *
 *   .rem  RemNote's own export (Export → "RemNote JSON", a zip with rem.json). Every rem knows
 *         whether it is a heading, a code block, a document or a flashcard, so the notes come
 *         out much cleaner than from the Markdown export.
 *   .md   RemNote's Markdown export: everything is a nested bullet list, code blocks indent
 *         only their first line, and empty rems are written as "- .". Tidied up here.
 *
 * Only rem.json is read; the other files of the export (account data, settings) are ignored.
 */
import type { ImportNote } from './convert'

// ---------------------------------------------------------------- rem.json

type RichText = (string | RichElement)[]
interface RichElement {
  i: string
  text?: string
  _id?: string
  url?: string
  b?: boolean
  l?: boolean
  u?: boolean
  q?: boolean
  code?: boolean
  cId?: string
  block?: boolean
}
interface Rem {
  _id: string
  key?: RichText
  value?: RichText | null
  parent?: string | null
  ch?: string[]
  f?: string
  type?: number
  enableBackSR?: boolean
  crt?: Record<string, Record<string, { _id?: string; s?: string; v?: unknown[] }>>
}
interface RemExport {
  docs: Rem[]
  documentRemToExportId?: string
}

export function isRemExport(json: unknown): json is RemExport {
  return !!json && typeof json === 'object' && Array.isArray((json as RemExport).docs)
}

const HEADING: Record<string, string> = { H0: '##', H1: '##', H2: '###', H3: '####' }

export function remnoteJson(data: RemExport): ImportNote[] {
  const rems = new Map(data.docs.map((r) => [r._id, r]))

  // Powerup slots (heading size, code language, "is folder" …) are rems of their own; they
  // are referenced from their owner's `crt` and must not show up as content.
  const slots = new Set<string>()
  for (const r of data.docs)
    for (const powerup of Object.values(r.crt ?? {})) for (const slot of Object.values(powerup)) if (slot?._id) slots.add(slot._id)

  // references may point at each other in a circle
  const plain = (rt?: RichText | null, depth = 0): string =>
    (rt ?? [])
      .map((e) => (typeof e === 'string' ? e : e.i === 'q' && e._id ? (depth < 3 ? plain(rems.get(e._id)?.key, depth + 1) : '') : (e.text ?? '')))
      .join('')

  const rich = (rt?: RichText | null): string =>
    (rt ?? [])
      .map((e) => {
        if (typeof e === 'string') return e
        switch (e.i) {
          case 'm': {
            let s = e.text ?? ''
            if (!s.trim()) return s
            if (e.code || e.q) return '`' + s + '`'
            if (e.b) s = `**${s}**`
            if (e.l) s = `*${s}*`
            if (e.url) s = `[${s}](${e.url})`
            if (e.cId) s = `{{${s}}}`
            return s
          }
          case 'q': {
            const title = e._id ? plain(rems.get(e._id)?.key).trim() : ''
            return title ? `[[${title}]]` : ''
          }
          case 'x':
            return e.block ? `$$${e.text ?? ''}$$` : `$${e.text ?? ''}$`
          case 'i':
            return e.url && !e.url.startsWith('/') ? `![](${e.url})` : ''
          default:
            return e.text ?? ''
        }
      })
      .join('')
      .replace(/\n+/g, ' ')

  // a rem has one parent; in a damaged file one could contain itself
  const used = new Set<string>()
  const children = (r: Rem): Rem[] =>
    (r.ch ?? [])
      .map((id) => rems.get(id))
      .filter((c): c is Rem => !!c && !slots.has(c._id) && c.type !== 2 && !used.has(c._id) && !!used.add(c._id))
      .sort((a, b) => ((a.f ?? '') < (b.f ?? '') ? -1 : (a.f ?? '') > (b.f ?? '') ? 1 : 0))

  const isDocument = (r: Rem) => !!r.crt?.o
  const isFolder = (r: Rem) => r.crt?.o?.f?.s === 'true'
  const codeOf = (r: Rem) => r.crt?.cd
  const headingOf = (r: Rem) => {
    const size = r.crt?.r?.s
    if (!size) return null
    const ref = (size.v?.[0] as RichElement | undefined)?._id
    const name = (ref && plain(rems.get(ref)?.key)) || size.s || 'H1'
    return HEADING[name] ?? '##'
  }

  const notes: ImportNote[] = []

  const renderDoc = (doc: Rem, folder: string) => {
    used.add(doc._id)
    const out: string[] = []
    const block = (s: string) => out.push(s, '')

    const walk = (r: Rem, depth: number, next?: Rem) => {
      if (isDocument(r)) {
        // a document inside a document becomes its own note, linked from here
        const title = plain(r.key).trim()
        if (!title) return
        renderDoc(r, folder ? `${folder}/${plain(doc.key).trim()}` : plain(doc.key).trim())
        const line = `[[${title}]]`
        if (depth === 0) block(line)
        else out.push(`${'  '.repeat(depth - 1)}- ${line}`)
        return
      }
      const code = codeOf(r)
      if (code) {
        if (out.length && out[out.length - 1] !== '') out.push('')
        const lang = code.l?.s ?? ''
        block('```' + lang + '\n' + plain(r.key).replace(/\s+$/, '') + '\n```')
        children(r).forEach((c, i, all) => walk(c, depth, all[i + 1]))
        return
      }
      const front = rich(r.key).trim()
      const back = rich(r.value).trim()
      const kids = children(r)
      let text = front
      if (back) text = `${front} ${r.enableBackSR ? '::' : '>>'} ${back}`

      const heading = headingOf(r)
      // a plain label right above a code block reads like a heading ("Statistics", "Basic Numpy:")
      const label = depth === 0 && !back && !kids.length && !!next && !!codeOf(next) && front.length <= 80
      if ((heading || label) && depth === 0 && text) {
        block(`${heading ?? '##'} ${text.replace(/:\s*$/, '')}`)
        kids.forEach((c, i, all) => walk(c, 0, all[i + 1]))
        return
      }
      if (text && text !== '.') {
        if (depth === 0) {
          // a rem whose children are the answers: Synapse's list card
          const listCard = !back && kids.length > 0 && /(>>>|::>|;;>)\s*$/.test(plain(r.key))
          block(listCard ? text.replace(/\s*(>>>|::>|;;>)\s*$/, ' >>') : text)
        } else out.push(`${'  '.repeat(depth - 1)}- ${text}`)
      }
      const childDepth = text && text !== '.' ? depth + 1 : depth
      kids.forEach((c, i, all) => walk(c, childDepth, all[i + 1]))
      if (depth === 0 && kids.length && out[out.length - 1] !== '') out.push('')
    }

    children(doc).forEach((c, i, all) => walk(c, 0, all[i + 1]))
    const title = plain(doc.key).trim().slice(0, 200) || 'RemNote'
    notes.push({ folder, title, markdown: out.join('\n').replace(/\n{3,}/g, '\n\n').trim() + '\n' })
  }

  // Start at the exported rem; a folder exports each of its documents.
  const start = (data.documentRemToExportId && rems.get(data.documentRemToExportId)) || null
  const roots = start ? [start] : data.docs.filter((r) => !r.parent && isDocument(r))
  const visit = (r: Rem, folder: string) => {
    if (isFolder(r)) {
      const name = plain(r.key).trim()
      for (const c of children(r)) visit(c, folder ? `${folder}/${name}` : name)
    } else renderDoc(r, folder)
  }
  roots.forEach((r) => visit(r, ''))
  return notes
}

// ---------------------------------------------------------------- Markdown export

/**
 * RemNote writes every rem as a bullet. Top-level rems become paragraphs, their children
 * stay a list; code blocks are moved out of the list (RemNote indents only their first
 * line, which breaks the list), "- ." placeholders are dropped, and a label right above a
 * code block becomes a heading.
 */
export function tidyRemnoteMarkdown(md: string): string {
  const lines = md.replace(/\r\n/g, '\n').split('\n')
  type Item = { kind: 'bullet'; indent: number; text: string } | { kind: 'code'; text: string } | { kind: 'text'; text: string }
  const items: Item[] = []
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i]
    const fence = line.match(/^(\s*)(?:[-*+]\s+)?```\s*([\w+-]*)\s*$/)
    if (fence) {
      const body: string[] = []
      let j = i + 1
      for (; j < lines.length && !/^\s*```\s*$/.test(lines[j]); j++) body.push(lines[j])
      if (body.length) body[0] = body[0].slice(Math.min(fence[1].length, body[0].length - body[0].trimStart().length))
      while (body.length && !body[body.length - 1].trim()) body.pop()
      items.push({ kind: 'code', text: '```' + fence[2] + '\n' + body.join('\n') + '\n```' })
      i = j
      continue
    }
    const bullet = line.match(/^(\s*)[-*+]\s+(.*)$/)
    if (bullet) {
      const text = bullet[2].trim()
      if (text === '.' || !text) continue
      items.push({ kind: 'bullet', indent: bullet[1].replace(/\t/g, '    ').length, text })
    } else if (line.trim()) items.push({ kind: 'text', text: line })
  }

  const out: string[] = []
  const blank = () => out.length && out[out.length - 1] !== '' && out.push('')
  items.forEach((it, i) => {
    if (it.kind === 'code') {
      blank()
      out.push(it.text, '')
    } else if (it.kind === 'text') out.push(it.text)
    else if (it.indent === 0) {
      blank()
      const next = items[i + 1]
      const label = next?.kind === 'code' && it.text.length <= 80 && !/ (>>|::|;;|<>) /.test(it.text)
      out.push(label ? `## ${it.text.replace(/:\s*$/, '')}` : it.text, '')
    } else {
      const level = Math.max(0, Math.round(it.indent / 4) - 1)
      out.push(`${'  '.repeat(level)}- ${it.text}`)
    }
  })
  return out.join('\n').replace(/\n{3,}/g, '\n\n').trim() + '\n'
}
