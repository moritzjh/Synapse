import { api, type NoteSummary } from '../api'
import { markdownToDoc } from '../ai/edits'
import { toDoc } from '../editor/doc'
import { drawDiagrams, walk } from '../publish/assets'
import { renderDoc, safeHref, type Block } from '../publish/render'

// A canvas shows many notes at once: a light, read-only picture of each instead of an editor.

const MAX_BLOCKS = 60
const cache = new Map<string, Promise<string>>()

function remember(key: string, make: () => Promise<string>): Promise<string> {
  const hit = cache.get(key)
  if (hit) return hit
  if (cache.size > 600) cache.clear()
  const job = make()
  job.catch(() => cache.delete(key)) // try again next time
  cache.set(key, job)
  return job
}

const textOf = (n: Block): string => (n.text ?? '') + (n.content ?? []).map(textOf).join('')

/** The part under a heading, as in "Note#Heading". */
function section(blocks: Block[], subpath?: string): Block[] {
  const want = subpath?.replace(/^#/, '').split('#').pop()?.trim().toLowerCase()
  if (!want) return blocks
  const from = blocks.findIndex((b) => b?.type === 'heading' && textOf(b).trim().toLowerCase() === want)
  if (from < 0) return blocks
  const level = Number(blocks[from].attrs?.level)
  const to = blocks.findIndex((b, i) => i > from && b?.type === 'heading' && Number(b.attrs?.level) <= level)
  return blocks.slice(from, to < 0 ? undefined : to)
}

async function draw(doc: Block, subpath?: string): Promise<string> {
  const part: Block = { type: 'doc', content: section(doc.content ?? [], subpath).slice(0, MAX_BLOCKS) }
  const codes = new Set<string>()
  walk(part, (n) => void (n.type === 'mermaid' && codes.add(String(n.attrs?.code ?? ''))))
  const diagrams = await drawDiagrams([...codes].filter((c) => c.trim()))
  return renderDoc(part, {
    cards: false,
    image: (src) => (src.startsWith('/uploads/') ? src : safeHref(src)),
    diagram: (code) => diagrams.get(code) ?? null,
    link: () => null,
    subpage: () => null,
  })
}

export const notePreview = (note: NoteSummary, subpath?: string) =>
  remember(`${note.id}:${note.updated_at}:${subpath ?? ''}`, async () => draw(toDoc((await api.getNote(note.id)).content) as Block, subpath))

/** Text cards hold Markdown. */
export const textPreview = (text: string) => remember(`t:${text}`, async () => draw((await markdownToDoc(text)) as Block))

/** First page of a PDF as a picture. */
export const pdfPreview = (url: string) =>
  remember(`p:${url}`, async () => {
    const { openPdfFile } = await import('../import/pdf')
    const doc = await openPdfFile(await (await fetch(url)).arrayBuffer())
    try {
      const page = await doc.getPage(1)
      const size = page.getViewport({ scale: 1 })
      const viewport = page.getViewport({ scale: 700 / size.width })
      const canvas = document.createElement('canvas')
      canvas.width = Math.ceil(viewport.width)
      canvas.height = Math.ceil(viewport.height)
      await page.render({ canvas, viewport }).promise
      return canvas.toDataURL('image/webp', 0.8)
    } finally {
      void doc.loadingTask.destroy()
    }
  })
