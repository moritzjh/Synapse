import { zipSync, strToU8 } from 'fflate'
import { extractWikilinks, titleOf, type Note, type NoteSummary } from '../api'
import { toDoc } from '../editor/doc'
import { lang, t } from '../i18n'
import { formulaStyles, loadAssets, uploadPath, walk, type Assets } from './assets'
import pageCss from './page.css?inline'
import { esc, renderDoc, type Block } from './render'

export interface PageOptions {
  /** Flashcards as questions that fold out, or as normal text. */
  cards: boolean
  /** Search engines may list the page. */
  indexed: boolean
}

export interface Page {
  note: Note
  doc: Block
}

export const pageOf = (note: Note): Page => ({ note, doc: toDoc(note.content) as Block })

// The same rules as for shared links, for wherever the file ends up: nothing runs, nothing is loaded.
const POLICY = "default-src 'none'; style-src 'unsafe-inline'; img-src data:; font-src data:; base-uri 'none'; form-action 'none'"

/** One whole page. `files` are the other pages of a site, by note id. */
async function render(page: Page, assets: Assets, options: PageOptions, files?: Map<number, { file: string; title: string }>, isStart = true) {
  const byTitle = new Map([...(files?.values() ?? [])].map((f) => [f.title.toLowerCase(), f.file]))
  const body = renderDoc(page.doc, {
    cards: options.cards,
    image: (src) => assets.images.get(src) ?? null,
    diagram: (code) => assets.diagrams.get(code) ?? null,
    link: (title) => byTitle.get(title.toLowerCase()) ?? null,
    subpage: (id) => {
      const f = files?.get(id)
      return f ? { href: f.file, title: titleOf(f.title) } : null
    },
  })
  const title = esc(titleOf(page.note.title))
  const start = files && !isStart ? `<p class="back"><a href="index.html">← ${esc(titleOf([...files.values()][0].title))}</a></p>` : ''
  return (
    `<!doctype html>\n<html lang="${lang}">\n<head>\n<meta charset="utf-8">\n<meta http-equiv="Content-Security-Policy" content="${POLICY}">\n` +
    `<meta name="viewport" content="width=device-width, initial-scale=1">\n<meta name="referrer" content="no-referrer">\n` +
    (options.indexed ? '' : '<meta name="robots" content="noindex, nofollow">\n') +
    `<title>${title}</title>\n<style>${pageCss}${await formulaStyles(body)}</style>\n</head>\n<body>\n<main>\n${start}<h1>${title}</h1>\n${body}\n</main>\n</body>\n</html>\n`
  )
}

export async function renderPage(page: Page, options: PageOptions): Promise<string> {
  return render(page, await loadAssets([page.doc]), options)
}

/** Name for a file that every system and web host accepts. */
export function slug(title: string): string {
  const plain = title.toLowerCase().replace(/ä/g, 'ae').replace(/ö/g, 'oe').replace(/ü/g, 'ue').replace(/ß/g, 'ss').normalize('NFD').replace(/\p{M}/gu, '')
  return plain.replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 60).replace(/-+$/, '') || 'seite'
}

/** The first page becomes index.html, the others lie next to it. */
export async function renderSite(pages: Page[], options: PageOptions): Promise<Record<string, string>> {
  const files = new Map<number, { file: string; title: string }>()
  const taken = new Set(['index', 'readme', 'con', 'nul', 'aux', 'prn'])
  pages.forEach(({ note }, i) => {
    let name = i ? slug(note.title) : 'index'
    for (let n = 2; i && taken.has(name); n++) name = `${slug(note.title)}-${n}`
    taken.add(name)
    files.set(note.id, { file: `${name}.html`, title: note.title })
  })
  const assets = await loadAssets(pages.map((p) => p.doc))
  const out: Record<string, string> = {}
  for (const [i, page] of pages.entries()) out[files.get(page.note.id)!.file] = await render(page, assets, options, files, i === 0)
  return out
}

export function zipSite(files: Record<string, string>): Uint8Array {
  // .nojekyll: GitHub Pages takes the files as they are
  return zipSync({ ...Object.fromEntries(Object.entries(files).map(([name, html]) => [name, strToU8(html)])), '.nojekyll': new Uint8Array() }, { level: 6 })
}

/** What will and what will not be readable, shown before anything leaves the computer. */
export interface Contents {
  /** Notes it links to: only the words of the link are on the page. */
  linked: NoteSummary[]
  /** Words of links to notes that do not exist. */
  dead: string[]
  images: number
  /** Images that lie on other servers. */
  remote: number
  /** PDFs and other files the note points to. */
  files: number
  tables: number
}

export function contentsOf(page: Page, notes: NoteSummary[]): Contents {
  const byTitle = new Map(notes.map((n) => [n.title.trim().toLowerCase(), n]))
  const byId = new Map(notes.map((n) => [n.id, n]))
  const linked = new Map<number, NoteSummary>()
  const files = new Set<string>()
  const c: Contents = { linked: [], dead: [], images: 0, remote: 0, files: 0, tables: 0 }
  walk(page.doc, (n) => {
    if (n.type === 'image') {
      if (uploadPath(String(n.attrs?.src ?? ''))) c.images++
      else c.remote++
    }
    if (n.type === 'database') c.tables++
    if (n.type === 'pageLink') {
      const note = byId.get(Number(n.attrs?.noteId))
      if (note) linked.set(note.id, note)
    }
    if (n.type === 'text') for (const m of n.marks ?? []) if (m.type === 'link' && /^\/?(uploads|attachments)\//.test(String(m.attrs?.href ?? ''))) files.add(String(m.attrs!.href))
    if (n.type !== 'codeBlock' && n.content?.some((x) => x.type === 'text'))
      for (const title of extractWikilinks(n.content.map((x) => x.text ?? '\n').join(''))) {
        const note = byTitle.get(title.toLowerCase())
        if (note) linked.set(note.id, note)
        else if (!c.dead.includes(title)) c.dead.push(title)
      }
  })
  linked.delete(page.note.id)
  c.files = files.size
  c.linked = [...linked.values()]
  return c
}

/** Saves a file. The web view of the desktop app may not be able to, so there the server puts it into Downloads. */
export async function saveFile(name: string, data: string | Uint8Array, desktop: boolean): Promise<string | null> {
  const blob = new Blob([data as BlobPart], { type: name.endsWith('.zip') ? 'application/zip' : 'text/html' })
  if (desktop) {
    const form = new FormData()
    form.append('file', blob, name)
    const res = await fetch('/api/save-file', { method: 'POST', body: form })
    if (!res.ok) throw new Error(t('Die Datei konnte nicht gespeichert werden.'))
    return (await res.json()).path
  }
  const a = document.createElement('a')
  a.href = URL.createObjectURL(blob)
  a.download = name
  a.click()
  setTimeout(() => URL.revokeObjectURL(a.href), 60_000)
  return null
}
