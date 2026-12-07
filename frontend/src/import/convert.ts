/**
 * Turns exports of other apps into Synapse notes (Markdown + folders).
 *
 *   Notion   "Markdown & CSV" export (.zip, may contain more zips)
 *   Obsidian vault folder or .zip – [[links]] already match, ![[embeds]] are rewritten
 *   RemNote  .rem export (see remnote.ts) or Markdown export – its flashcard syntax is mapped to Synapse's
 *   Markdown any folder / zip of .md files (Bear, Logseq, Joplin, …)
 */
import { unzipSync } from 'fflate'
import { isRemExport, remnoteJson, tidyRemnoteMarkdown } from './remnote'

export type Source = 'notion' | 'obsidian' | 'remnote' | 'markdown'

export interface InputFile {
  path: string // relative, "/"-separated
  data: Uint8Array
}

export interface ImportNote {
  folder: string
  title: string
  markdown: string
}

const IMAGE = /\.(png|jpe?g|gif|webp|avif)$/i
const utf8 = new TextDecoder()

/** Unpacks zips (recursively – Notion splits big exports into nested zips). A RemNote .rem is a zip too. */
export function expand(files: InputFile[]): InputFile[] {
  const out: InputFile[] = []
  const walk = (f: InputFile, depth: number) => {
    if (/\.(zip|rem)$/i.test(f.path) && depth < 3) {
      const entries = unzipSync(f.data)
      const base = depth ? f.path.replace(/\.(zip|rem)$/i, '') + '/' : ''
      for (const [name, data] of Object.entries(entries)) {
        if (name.endsWith('/') || name.startsWith('__MACOSX/')) continue
        walk({ path: base + name, data }, depth + 1)
      }
    } else out.push(f)
  }
  files.forEach((f) => walk(f, 0))
  return out
}

// "Page 1a2b…(32 hex)" → "Page"; Notion also uses short 4-char suffixes in newer exports
const NOTION_ID = /\s+[0-9a-f]{32}$|\s+[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i
const cleanNotion = (seg: string) => {
  const m = seg.match(/^(.*?)(\.[a-z0-9]+)?$/i)!
  return m[1].replace(/_all$/, '').replace(NOTION_ID, '') + (m[2] ?? '')
}

function stripFrontMatter(md: string) {
  return md.replace(/^\uFEFF?---\r?\n[\s\S]*?\r?\n---\r?\n/, '')
}

const decodePath = (p: string) => {
  try {
    return decodeURIComponent(p)
  } catch {
    return p
  }
}

/** Resolves "../a/b.png" against the folder of the Markdown file. */
function resolve(dir: string, rel: string) {
  const parts = dir ? dir.split('/') : []
  for (const seg of rel.split('/')) {
    if (seg === '..') parts.pop()
    else if (seg && seg !== '.') parts.push(seg)
  }
  return parts.join('/')
}

/** Notion CSV database → Markdown table. */
function csvToTable(csv: string): string {
  const rows: string[][] = []
  let row: string[] = []
  let cell = ''
  let quoted = false
  const text = csv.replace(/^\uFEFF/, '')
  for (let i = 0; i < text.length; i++) {
    const c = text[i]
    if (quoted) {
      if (c === '"' && text[i + 1] === '"') {
        cell += '"'
        i++
      } else if (c === '"') quoted = false
      else cell += c
    } else if (c === '"') quoted = true
    else if (c === ',') {
      row.push(cell)
      cell = ''
    } else if (c === '\n' || c === '\r') {
      if (c === '\r' && text[i + 1] === '\n') i++
      row.push(cell)
      rows.push(row)
      row = []
      cell = ''
    } else cell += c
  }
  if (cell || row.length) {
    row.push(cell)
    rows.push(row)
  }
  const clean = rows.filter((r) => r.some((c) => c.trim()))
  if (!clean.length) return ''
  const width = Math.max(...clean.map((r) => r.length))
  const esc = (s: string) => s.replace(/\|/g, '\\|').replace(/\n/g, ' ').replace(/\s+[0-9a-f]{32}(\.md)?/gi, '')
  const line = (r: string[]) => '| ' + Array.from({ length: width }, (_, i) => esc(r[i] ?? '')).join(' | ') + ' |'
  return [line(clean[0]), '|' + ' --- |'.repeat(width), ...clean.slice(1).map(line)].join('\n')
}

/** RemNote flashcard syntax → Synapse (">>", "::", "{{cloze}}" with list cards for multi-line answers). */
export function remnoteCards(md: string): string {
  return md
    .split('\n')
    .map((line) => {
      let l = line
      l = l.replace(/\s*(>>>|::>|;;>|<>>|>><)\s*$/, ' >>') // multi-line answer in the children
      l = l.replace(/ <> /, ' :: ') // both directions
      l = l.replace(/ ;; /, ' >> ') // descriptor
      const back = l.match(/^(\s*(?:[-*+]\s+)?)(.+?) << (.+)$/) // backwards only
      if (back) l = `${back[1]}${back[3]} >> ${back[2]}`
      return l
    })
    .join('\n')
}

export interface Prepared {
  notes: ImportNote[]
  /** path in the export → image data, uploaded on demand */
  images: Map<string, Uint8Array>
  skipped: number
}

export function prepare(source: Source, raw: InputFile[]): Prepared {
  const files = expand(raw).map((f) => ({ ...f, path: f.path.replace(/\\/g, '/').replace(/^\/+/, '') }))
  // a zip / folder usually has one top folder ("Export-…", the vault name) – drop it
  const tops = new Set(files.map((f) => (f.path.includes('/') ? f.path.split('/')[0] : '')))
  const strip = tops.size === 1 && !tops.has('') ? [...tops][0].length + 1 : 0

  const images = new Map<string, Uint8Array>()
  const md: InputFile[] = []
  const csv: InputFile[] = []
  let skipped = 0
  const remNotes: ImportNote[] = []
  for (const f of files) {
    const path = f.path.slice(strip)
    if (!path || /(^|\/)\.(obsidian|trash|git|synapse)(\/|$)/.test(path)) continue
    if (/(^|\/)rem\.json$/i.test(f.path)) {
      // RemNote's own export; its other files (account, settings) are not needed
      try {
        const json = JSON.parse(utf8.decode(f.data))
        if (isRemExport(json)) remNotes.push(...remnoteJson(json))
      } catch {
        skipped++
      }
      continue
    }
    if (/\.json$/i.test(path) && files.some((g) => /(^|\/)rem\.json$/i.test(g.path))) continue
    if (/\.(md|markdown|txt)$/i.test(path)) md.push({ path, data: f.data })
    else if (/\.csv$/i.test(path) && source === 'notion') csv.push({ path, data: f.data })
    else if (IMAGE.test(path)) images.set(path, f.data)
    else skipped++
  }

  // Notion writes "DB.csv" and "DB_all.csv" (all rows) – keep the complete one
  const csvNames = new Set(csv.map((c) => c.path))
  const tables = csv.filter((c) => !(csvNames.has(c.path.replace(/\.csv$/i, '_all.csv'))))

  const clean = (p: string) => (source === 'notion' ? p.split('/').map(cleanNotion).join('/') : p)
  const titleOfPath = (p: string) => clean(p).split('/').pop()!.replace(/(_all)?\.(md|markdown|txt|csv)$/i, '')

  const notes: ImportNote[] = [...remNotes]
  for (const f of md) {
    const cleaned = clean(f.path)
    const dir = f.path.split('/').slice(0, -1).join('/')
    const title = titleOfPath(f.path)
    let text = stripFrontMatter(utf8.decode(f.data)).replace(/\r\n/g, '\n')

    if (source === 'notion') {
      // the first line repeats the title
      text = text.replace(/^\s*#\s+(.+)\n/, (m, h: string) => (h.trim() === title ? '' : m))
      // [Text](Other%20Page%20<id>.md) → [[Other Page]]; links to CSV databases too
      text = text.replace(/(?<!!)\[([^\]]*)\]\(([^)]+?\.(?:md|csv))\)/g, (_m, label: string, target: string) => {
        if (/^https?:/i.test(target)) return _m
        const t = titleOfPath(decodePath(target))
        return label && label !== t ? `[[${t}|${label}]]` : `[[${t}]]`
      })
    }
    if (source === 'remnote') text = remnoteCards(tidyRemnoteMarkdown(text))

    // ![alt](relative/image.png) → marker the importer replaces with the upload URL
    text = text.replace(/!\[([^\]]*)\]\(([^)\s]+)(?:\s+"[^"]*")?\)/g, (m, alt: string, target: string) => {
      if (/^(https?:|data:|\/uploads\/)/i.test(target)) return m
      const path = resolve(dir, decodePath(target))
      return images.has(path) ? `![${alt}](synapse-import:${path})` : m
    })
    // Obsidian embeds ![[image.png]] / ![[image.png|300]]
    text = text.replace(/!\[\[([^\]|#]+)(?:[|#][^\]]*)?\]\]/g, (m, name: string) => {
      const path = findImage(images, dir, name.trim())
      return path ? `![](synapse-import:${path})` : m
    })

    const folder = cleaned.split('/').slice(0, -1).join('/')
    notes.push({ folder, title, markdown: text.trim() + '\n' })
  }
  for (const c of tables) {
    const table = csvToTable(utf8.decode(c.data))
    if (table) notes.push({ folder: clean(c.path).split('/').slice(0, -1).join('/'), title: titleOfPath(c.path), markdown: table + '\n' })
  }
  return { notes, images, skipped }
}

function findImage(images: Map<string, Uint8Array>, dir: string, name: string): string | null {
  const direct = resolve(dir, name)
  if (images.has(direct)) return direct
  if (images.has(name)) return name
  const base = name.split('/').pop()!
  for (const p of images.keys()) if (p === base || p.endsWith('/' + base)) return p
  return null
}
