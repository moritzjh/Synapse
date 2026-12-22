import katexCss from 'katex/dist/katex.min.css?inline'
import type { Block } from './render'

/** Everything a page needs besides its text, put into the page itself: it never loads anything. */
export interface Assets {
  images: Map<string, string>
  diagrams: Map<string, string>
}

const MAX_SIDE = 2000

const asDataUrl = (blob: Blob) =>
  new Promise<string>((resolve, reject) => {
    const reader = new FileReader()
    reader.onload = () => resolve(String(reader.result))
    reader.onerror = () => reject(reader.error)
    reader.readAsDataURL(blob)
  })

/** The path of a file that was added to Synapse; null for everything else, such as images on other servers. */
export function uploadPath(src: string): string | null {
  try {
    const url = new URL(src, location.origin)
    return url.origin === location.origin && url.pathname.startsWith('/uploads/') ? url.pathname : null
  } catch {
    return null
  }
}

/** Drawing photos anew makes them smaller and leaves out what a camera writes into them, such as the place. */
async function embedImage(path: string): Promise<string | null> {
  const res = await fetch(path)
  const blob = res.ok ? await res.blob() : null
  const type = blob?.type.split(';')[0] ?? ''
  if (!blob || !type.startsWith('image/')) return null
  if (type === 'image/gif' || type === 'image/svg+xml') return asDataUrl(blob) // may move, or be drawn at any size
  const bitmap = await createImageBitmap(blob)
  const scale = Math.min(1, MAX_SIDE / Math.max(bitmap.width, bitmap.height))
  const canvas = document.createElement('canvas')
  canvas.width = Math.max(1, Math.round(bitmap.width * scale))
  canvas.height = Math.max(1, Math.round(bitmap.height * scale))
  canvas.getContext('2d')!.drawImage(bitmap, 0, 0, canvas.width, canvas.height)
  bitmap.close()
  return canvas.toDataURL(type === 'image/jpeg' ? type : 'image/webp', 0.86) // a browser that cannot write WebP makes a PNG
}

/** Diagrams become pictures: whatever is in one, a picture cannot run or load anything. */
export function drawDiagrams(codes: string[]): Promise<Map<string, string>> {
  if (!codes.length) return Promise.resolve(new Map())
  // one after the other: the settings below count for the whole library
  drawing = drawing.then(() => drawAll(codes), () => drawAll(codes))
  return drawing
}
let drawing: Promise<Map<string, string>> = Promise.resolve(new Map())

async function drawAll(codes: string[]): Promise<Map<string, string>> {
  const out = new Map<string, string>()
  const mermaid = (await import('mermaid')).default
  // light on a light card, readable in both themes; text as SVG text, HTML inside a picture is not shown everywhere
  mermaid.initialize({ startOnLoad: false, theme: 'neutral', securityLevel: 'strict', htmlLabels: false, fontFamily: 'sans-serif' })
  try {
    for (const [i, code] of codes.entries()) {
      const id = `publish-${Date.now()}-${i}`
      try {
        const { svg } = await mermaid.render(id, code)
        const el = new DOMParser().parseFromString(svg, 'text/html').querySelector('svg')
        const [, , w, h] = (el?.getAttribute('viewBox') ?? '').split(/[\s,]+/).map(Number)
        if (!el || !(w > 0) || !(h > 0)) continue
        el.setAttribute('width', String(Math.ceil(w)))
        el.setAttribute('height', String(Math.ceil(h)))
        el.removeAttribute('style')
        const xml = new XMLSerializer().serializeToString(el)
        out.set(code, await asDataUrl(new Blob([xml], { type: 'image/svg+xml' })))
      } catch {
        document.getElementById('d' + id)?.remove() // not a valid diagram: its text is shown
      }
    }
  } finally {
    const dark = window.matchMedia('(prefers-color-scheme: dark)').matches
    mermaid.initialize({ startOnLoad: false, theme: dark ? 'dark' : 'neutral', securityLevel: 'strict' }) // as in editor/Mermaid.tsx
  }
  return out
}

export function walk(node: Block, visit: (n: Block) => void) {
  if (!node || typeof node !== 'object') return
  visit(node)
  if (Array.isArray(node.content)) node.content.forEach((c) => walk(c, visit))
}

export async function loadAssets(docs: Block[]): Promise<Assets> {
  const images = new Map<string, string>()
  const wanted = new Set<string>()
  const codes = new Set<string>()
  for (const doc of docs)
    walk(doc, (n) => {
      if (n.type === 'image' && uploadPath(String(n.attrs?.src ?? ''))) wanted.add(String(n.attrs!.src))
      if (n.type === 'mermaid' && String(n.attrs?.code ?? '').trim()) codes.add(String(n.attrs!.code))
    })
  for (const src of wanted) {
    const data = await embedImage(uploadPath(src)!).catch(() => null)
    if (data) images.set(src, data)
  }
  return { images, diagrams: await drawDiagrams([...codes]) }
}

// ---- formulas ---------------------------------------------------------------------------

const FACE = /@font-face\{[^}]*\}/g
const fontCache = new Map<string, Promise<string>>()

/** The styles for the formulas in `html`, with only the fonts they use. Empty if there are none. */
export async function formulaStyles(html: string): Promise<string> {
  if (!html.includes('class="katex')) return ''
  // the browser knows best which font a character gets
  const probe = document.createElement('div')
  probe.style.cssText = 'position:absolute;visibility:hidden;left:-9999px'
  probe.innerHTML = [...new DOMParser().parseFromString(html, 'text/html').querySelectorAll('.katex')].map((el) => el.outerHTML).join('')
  document.body.append(probe)
  const used = new Set<string>()
  for (const el of probe.querySelectorAll('.katex-html *')) {
    if (![...el.childNodes].some((c) => c.nodeType === Node.TEXT_NODE)) continue
    const s = getComputedStyle(el)
    const family = s.fontFamily.split(',')[0].replace(/["']/g, '').trim()
    used.add(`${family}|${Number(s.fontWeight) >= 600 ? 700 : 400}|${s.fontStyle === 'italic' ? 'italic' : 'normal'}`)
  }
  probe.remove()
  const faces: string[] = []
  for (const face of katexCss.match(FACE) ?? []) {
    const value = (key: string) => face.match(new RegExp(`${key}:\\s*["']?([^;"'}]+)`))?.[1].trim() ?? ''
    const weight = value('font-weight').replace('normal', '400').replace('bold', '700')
    if (!used.has(`${value('font-family')}|${weight}|${value('font-style')}`)) continue
    const url = face.match(/url\(["']?([^)"']+)["']?\)\s*format\(["']?woff2/)?.[1]
    if (!url) continue
    if (!fontCache.has(url)) fontCache.set(url, url.startsWith('data:') ? Promise.resolve(url) : fetch(url).then(async (r) => asDataUrl(new Blob([await r.arrayBuffer()], { type: 'font/woff2' }))))
    faces.push(`@font-face{font-family:${value('font-family')};font-weight:${weight};font-style:${value('font-style')};src:url(${await fontCache.get(url)}) format("woff2")}`)
  }
  return faces.join('') + katexCss.replace(FACE, '')
}
