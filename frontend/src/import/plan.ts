import { api, cardApi, request, type Note } from '../api'
import { uploadImage } from '../editor/upload'
import { t } from '../i18n'
import type { AnkiCard } from './anki'
import type { InputFile, Source } from './convert'
import { applyProgress, type Learned } from './progress'
import { isCardFile, parseCards } from './table'
import { unzip, zipNames } from './unzip'

/**
 * Importing in two steps: look at the files and say what is in them (`makePlans`), then create
 * the notes (`runPlan`). Synapse finds out by itself which app a file comes from.
 */

export type Kind = 'anki' | 'cards' | 'table' | 'word' | 'pdf' | Source

export const APPS: Record<Kind, { name: string; folder: string }> = {
  anki: { name: 'Anki', folder: 'Anki' },
  cards: { name: t('Kartenliste'), folder: t('Karten') },
  table: { name: t('Tabelle'), folder: 'Import' },
  word: { name: 'Word', folder: 'Word' },
  pdf: { name: 'PDF', folder: 'PDFs' },
  notion: { name: 'Notion', folder: 'Notion' },
  obsidian: { name: 'Obsidian', folder: 'Obsidian' },
  remnote: { name: 'RemNote', folder: 'RemNote' },
  markdown: { name: 'Markdown', folder: 'Import' },
}

type Json = Record<string, unknown>
type Report = (label: string) => void
type Body = { markdown: string } | { content: Json }
interface Making {
  /** address of a picture that was handed in before */
  url: (name: string) => string | undefined
  report: Report
  keepPdf: boolean
}

interface PlanNote {
  folder: string
  title: string
  /** names of the pictures it shows */
  images: string[]
  body: (m: Making) => Body | Promise<Body>
  learned?: Learned[]
}

export interface Plan {
  kind: Kind
  folder: string
  notes: PlanNote[]
  images: Map<string, Uint8Array>
  /** known only where the file itself lists cards */
  cards?: number
  /** cards that bring their progress along */
  known: number
  suspended: number
  skipped: number
  /** put the original into the note, too (PDF) */
  keepPdf?: boolean
}

export interface PickedFile {
  path: string
  file: File
}

// ---------------------------------------------------------------- what is it?

const ext = (path: string) => path.split('/').pop()!.match(/\.([a-z0-9]+)$/i)?.[1].toLowerCase() ?? ''
const bytes = async (f: PickedFile) => new Uint8Array(await f.file.arrayBuffer())
const NOTION = /[\s-][0-9a-f]{32}(\.|\/|$)|ExportBlock-|^Export-[0-9a-f]{8}/i
const IMAGE = /^(png|jpe?g|gif|webp|avif)$/

/** Which app names like these come from. */
function appOf(names: string[]): Source {
  if (names.some((n) => /(^|\/)rem\.json$/i.test(n))) return 'remnote'
  if (names.some((n) => /(^|\/)\.obsidian\//.test(n))) return 'obsidian'
  return names.some((n) => NOTION.test(n)) ? 'notion' : 'markdown'
}

async function kindOf(f: PickedFile): Promise<Kind | null> {
  const e = ext(f.path)
  if (e === 'apkg' || e === 'colpkg') return 'anki'
  if (e === 'pdf') return 'pdf'
  if (e === 'docx') return 'word'
  if (e === 'rem') return 'remnote'
  if (e === 'csv' || e === 'tsv' || e === 'txt') return isCardFile(f.path, await f.file.text()) ? 'cards' : e === 'txt' ? 'markdown' : 'table'
  if (e === 'md' || e === 'markdown') return 'markdown'
  if (e !== 'zip') return null
  const names = zipNames(await bytes(f))
  if (names.some((n) => /^collection\.anki2/.test(n))) return 'anki'
  if (names.includes('word/document.xml')) return 'word'
  if (names.some((n) => /\.(md|markdown|txt|csv|zip)$|(^|\/)rem\.json$/i.test(n))) return appOf([f.path, ...names])
  return null
}

export interface Found {
  plans: Plan[]
  /** files Synapse can do nothing with */
  unknown: string[]
  /** files that looked right but could not be read */
  failed: string[]
}

export async function makePlans(files: PickedFile[], report: Report): Promise<Found> {
  report(t('Lese Dateien…'))
  const groups = new Map<Kind, PickedFile[]>()
  const add = (k: Kind, f: PickedFile) => void (groups.get(k)?.push(f) ?? groups.set(k, [f]))
  const unknown: string[] = []
  const loose: PickedFile[] = []

  // A folder with notes belongs together, with its pictures and links
  const inFolder = files.filter((f) => f.path.includes('/'))
  const whole = inFolder.some((f) => /^(md|markdown)$/.test(ext(f.path)))
  if (whole) for (const f of inFolder) add(appOf(inFolder.map((x) => x.path)), f)
  for (const f of whole ? files.filter((x) => !x.path.includes('/')) : files) {
    if (/(^|\/)\.|(^|\/)__MACOSX\//.test(f.path)) continue
    const kind = await kindOf(f).catch(() => null)
    if (kind) add(kind, f)
    else if (IMAGE.test(ext(f.path))) loose.push(f)
    else unknown.push(f.path)
  }
  // pictures next to notes belong to them
  if (groups.has('markdown')) groups.get('markdown')!.push(...loose)
  else unknown.push(...loose.map((f) => f.path))

  const plans: Plan[] = []
  const failed: string[] = []
  for (const [kind, list] of groups) {
    // notes that link to each other are read together, everything else file by file
    const parts = ['notion', 'obsidian', 'markdown'].includes(kind) || kind === 'pdf' ? [list] : list.map((f) => [f])
    const made: Plan[] = []
    for (const part of parts) {
      try {
        if (kind === 'anki') report(t('Lese Anki-Datei…'))
        const plan = kind === 'anki' ? await ankiPlan(part[0]) : kind === 'cards' ? await cardFilePlan(part[0]) : kind === 'word' ? await wordPlan(part[0]) : kind === 'pdf' ? pdfPlan(part) : await notesPlan(kind, part)
        if (plan.notes.length) made.push(plan)
        else failed.push(`${part[0].path}: ${kind === 'notion' ? t('Keine Notizen gefunden. Wähle beim Export „Markdown & CSV“.') : t('Darin sind keine Notizen oder Karten.')}`)
      } catch (e) {
        failed.push(`${part[0].path}: ${(e as Error).message}`)
      }
    }
    if (made.length) plans.push(made.reduce(together))
  }
  return { plans, unknown, failed }
}

const together = (a: Plan, b: Plan): Plan => ({
  ...a,
  notes: [...a.notes, ...b.notes],
  images: new Map([...a.images, ...b.images]),
  cards: a.cards === undefined ? b.cards : a.cards + (b.cards ?? 0),
  known: a.known + b.known,
  suspended: a.suspended + b.suspended,
  skipped: a.skipped + b.skipped,
})

const empty = (kind: Kind): Plan => ({ kind, folder: APPS[kind].folder, notes: [], images: new Map(), known: 0, suspended: 0, skipped: 0 })

// ---------------------------------------------------------------- cards

/** Cards per note, so huge decks stay pleasant to open. */
const PER_NOTE = 150

/** Text with "\n" and \uE000latex\uE001 markers → TipTap inline nodes. */
function inline(text: string): Json[] {
  const out: Json[] = []
  text.split('\n').forEach((line, i) => {
    if (i) out.push({ type: 'hardBreak' })
    line.split(/\uE000([^\uE001]*)\uE001/).forEach((part, j) => {
      if (j % 2) out.push({ type: 'inlineMath', attrs: { latex: part } })
      else if (part) out.push({ type: 'text', text: part })
    })
  })
  return out
}

function cardBlocks(card: AnkiCard, url: (name: string) => string | undefined): Json[] {
  const content =
    card.kind === 'cloze' || !card.back
      ? inline(card.front)
      : [...inline(card.front), { type: 'text', text: card.kind === 'reverse' ? ' :: ' : ' >> ' }, ...inline(card.back)]
  const blocks: Json[] = [{ type: 'paragraph', content }]
  for (const name of card.images) {
    const src = url(name)
    if (src) blocks.push({ type: 'image', attrs: { src, alt: name.split('/').pop()! } })
  }
  return blocks
}

/** "What is this?" with ten pictures is ten cards, but in one note the question tells cards apart: it gets a number. */
function numbered(cards: AnkiCard[]): AnkiCard[] {
  const seen = new Map<string, string[]>()
  return cards.map((c) => {
    if (c.kind === 'cloze' || !c.back) return c
    const key = c.front.replace(/\s+/g, ' ')
    const what = `${c.back}\n${c.images.join()}`
    const before = seen.get(key) ?? []
    if (before.includes(what)) return c // the same card twice
    seen.set(key, [...before, what])
    return before.length ? { ...c, front: `${c.front} (${before.length + 1})` } : c
  })
}

function cardNotes(cards: AnkiCard[], folder: string, title: string): PlanNote[] {
  const notes: PlanNote[] = []
  for (let start = 0; start < cards.length; start += PER_NOTE) {
    const chunk = numbered(cards.slice(start, start + PER_NOTE))
    notes.push({
      folder,
      title: start ? `${title} (${start / PER_NOTE + 1})` : title,
      images: chunk.flatMap((c) => c.images),
      body: ({ url }) => ({ content: { type: 'doc', content: chunk.flatMap((c) => cardBlocks(c, url)) } }),
      learned: chunk,
    })
  }
  return notes
}

async function ankiPlan(f: PickedFile): Promise<Plan> {
  const { readAnkiPackage } = await import('./anki') // sql.js + zstd only load when needed
  const pkg = await readAnkiPackage(f.file)
  // several files may each have their own "image.png"
  const own = (name: string) => `${f.path}/${name}`
  for (const deck of pkg.decks) for (const c of deck.cards) c.images = c.images.map(own)
  const images = new Map([...pkg.media].map(([name, data]) => [own(name), data]))
  const plan = { ...empty('anki'), images, suspended: pkg.suspended, cards: 0 }
  for (const deck of pkg.decks) {
    const path = deck.path.length ? deck.path : ['Default']
    plan.notes.push(...cardNotes(deck.cards, path.slice(0, -1).join('/'), path[path.length - 1]))
    plan.cards += deck.cards.reduce((n, c) => n + (c.kind === 'reverse' ? 2 : 1), 0)
    plan.known += deck.cards.reduce((n, c) => n + (c.progress ?? []).slice(0, c.kind === 'reverse' ? 2 : 1).filter(Boolean).length, 0)
  }
  return plan
}

/** Cards from a list of questions and answers. */
export function listPlan(rows: [string, string][], title: string, both: boolean): Plan {
  const cards = rows.map(([front, back]): AnkiCard => ({ kind: both ? 'reverse' : 'basic', front, back, images: [] }))
  return { ...empty('cards'), notes: cardNotes(cards, '', title), cards: cards.length * (both ? 2 : 1) }
}

async function cardFilePlan(f: PickedFile): Promise<Plan> {
  return listPlan(parseCards(await f.file.text()).rows, f.path.split('/').pop()!.replace(/\.[^.]+$/, ''), false)
}

// ---------------------------------------------------------------- notes

const MARKER = /\(synapse-import:([^)]+)\)/g
const markdownNote = (n: { folder: string; title: string; markdown: string }): PlanNote => ({
  folder: n.folder,
  title: n.title,
  images: [...n.markdown.matchAll(MARKER)].map((m) => decodeURIComponent(m[1])),
  body: ({ url }) => ({ markdown: n.markdown.replace(MARKER, (_m, p: string) => `(${url(decodeURIComponent(p)) ?? p})`) }),
})

async function notesPlan(kind: Source | 'table', list: PickedFile[]): Promise<Plan> {
  const source = kind === 'table' ? 'notion' : kind // the same as a database of Notion
  const { prepare } = await import('./convert')
  const input: InputFile[] = await Promise.all(list.map(async (f) => ({ path: f.path.replace(/\.tsv$/i, '.csv'), data: await bytes(f) })))
  const { notes, images, skipped } = prepare(source, input)
  // parents before subpages, so "A.md" exists when "A/B.md" is created
  notes.sort((a, b) => a.folder.split('/').length - b.folder.split('/').length || a.folder.localeCompare(b.folder))
  return { ...empty(kind), notes: notes.map(markdownNote), images, skipped }
}

async function wordPlan(f: PickedFile): Promise<Plan> {
  const { readWord } = await import('./docx')
  const { note, images } = readWord(f.path, unzip(await bytes(f)))
  return { ...empty('word'), notes: [markdownNote(note)], images }
}

function pdfPlan(list: PickedFile[]): Plan {
  return {
    ...empty('pdf'),
    notes: list.map(({ file: f }) => ({
      folder: '',
      title: f.name.replace(/\.pdf$/i, ''),
      images: [],
      body: async ({ report, keepPdf }) => {
        const { pdfToMarkdown } = await import('./pdf') // pdf.js only loads when needed
        const { markdown } = await pdfToMarkdown(await f.arrayBuffer(), (p, n) => report(t('Lese {name} – Seite {p} von {n}', { name: f.name, p, n })))
        if (!keepPdf) return { markdown }
        const url = await uploadImage(new File([f], f.name.replace(/[^\w.-]+/g, '_'), { type: 'application/pdf' }))
        return { markdown: `[${t('Original-PDF')}: ${f.name.replace(/[[\]\\]/g, '')}](${url})\n\n${markdown}` }
      },
    })),
  }
}

// ---------------------------------------------------------------- doing it

const MIME: Record<string, string> = { png: 'image/png', jpg: 'image/jpeg', jpeg: 'image/jpeg', gif: 'image/gif', webp: 'image/webp', avif: 'image/avif' }

export interface Result {
  /** the notes that were made: id and when, because ids start again in another folder of notes */
  made: [number, number][]
  folders: string[]
  folder: string
  cards: number
  known: number
  images: number
  skipped: number
  failed: string[]
  stopped: boolean
}

export async function runPlans(plans: Plan[], report: (label: string, done: number, total: number) => void, stop: AbortSignal): Promise<Result> {
  const total = plans.reduce((n, p) => n + p.notes.length, 0)
  const result: Result = { made: [], folders: [], folder: plans[0].folder, cards: 0, known: 0, images: 0, skipped: plans.reduce((n, p) => n + p.skipped, 0), failed: [], stopped: false }
  const before = await cardApi.stats().then((s) => s.total, () => 0)
  const foldersBefore = await api.tree().then((x) => new Set(x.folders), () => null)
  let done = 0
  for (const plan of plans) {
    const base = plan.folder.trim().replace(/^\/+|\/+$/g, '')
    const urls = new Map<string, string>()
    for (const n of plan.notes) {
      if (stop.aborted) break
      const say = (label: string) => report(label, done, total)
      say(t('Lege Notizen an: {path}', { path: [...n.folder.split('/'), n.title].filter(Boolean).join(' › ') }))
      try {
        for (const name of n.images) {
          const data = plan.images.get(name)
          const type = MIME[ext(name)]
          if (urls.has(name) || !data || !type) continue
          try {
            urls.set(name, await uploadImage(new File([new Uint8Array(data)], name.split('/').pop()!, { type })))
            result.images++
          } catch {
            /* skip a broken image, keep the note */
          }
        }
        const body = await n.body({ url: (name) => urls.get(name), report: say, keepPdf: !!plan.keepPdf })
        const where = { title: n.title, folder: [base, n.folder].filter(Boolean).join('/') }
        const note = await request<Note>('/notes', { method: 'POST', body: JSON.stringify('markdown' in body ? { ...where, markdown: body.markdown } : { ...where, content: JSON.stringify(body.content) }) })
        result.made.push([note.id, note.created_at])
        if (n.learned) result.known += await applyProgress(note.id, n.learned)
      } catch (e) {
        result.failed.push(`${n.title}: ${(e as Error).message}`)
      }
      done++
    }
  }
  result.stopped = stop.aborted
  if (foldersBefore) result.folders = await api.tree().then((x) => x.folders.filter((f) => !foldersBefore.has(f)), () => [])
  result.cards = Math.max(0, (await cardApi.stats().then((s) => s.total, () => before)) - before)
  return result
}

// ---------------------------------------------------------------- taking it back

const LAST = 'synapse.lastImport'
/** Notes and folders an import made. */
export type LastImport = Pick<Result, 'made' | 'folders'> & { at: number }

export function rememberImport(last: LastImport | null) {
  try {
    if (last) localStorage.setItem(LAST, JSON.stringify(last))
    else localStorage.removeItem(LAST)
  } catch {
    /* only the button is missing then */
  }
}

export function lastImport(): LastImport | null {
  try {
    const v = JSON.parse(localStorage.getItem(LAST) ?? 'null')
    return v && Array.isArray(v.made) && Array.isArray(v.folders) ? v : null
  } catch {
    return null
  }
}

/** Puts the notes of an import into the trash, and folders that were made for it and are empty again. */
export async function undoImport(last: LastImport, report: (done: number, total: number) => void) {
  const there = new Map((await api.tree()).notes.map((n) => [n.id, n.created_at]))
  const ids = last.made.filter(([id, at]) => there.get(id) === at).map(([id]) => id)
  for (const [i, id] of ids.entries()) {
    report(i, ids.length)
    await api.deleteNote(id)
  }
  const { notes, folders, canvases = [] } = await api.tree()
  const used = [...notes, ...canvases].map((n) => n.path)
  const gone = last.folders.filter((f) => folders.includes(f) && !used.some((p) => p.startsWith(f + '/')) && !folders.some((x) => x.startsWith(f + '/') && !last.folders.includes(x)))
  for (const f of gone.filter((x) => !gone.some((y) => x.startsWith(y + '/')))) await api.deleteFolder(f)
  rememberImport(null)
}
