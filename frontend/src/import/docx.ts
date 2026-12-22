import { marker, type ImportNote } from './convert'

/**
 * Word documents (.docx) → Markdown: headings, bold/italic, lists, tables, links, pictures and
 * formulas. Works on the XML inside the file; nothing in it is ever run or shown as HTML.
 */

const children = (n: Element | null | undefined, name?: string) => [...(n?.children ?? [])].filter((c) => !name || c.localName === name)
const child = (n: Element | null | undefined, name: string) => children(n, name)[0]
const attr = (n: Element | undefined, name: string) => [...(n?.attributes ?? [])].find((a) => a.localName === name)?.value ?? ''
/** A number from the file; more than Word itself allows would only freeze the browser. */
const count = (n: Element | undefined, max: number) => Math.min(max, Math.max(0, Math.floor(Number(attr(n, 'val'))) || 0))
const on = (n: Element | undefined) => !!n && !['0', 'false', 'none'].includes(attr(n, 'val'))
const escape = (s: string) => s.replace(/([\\`*_[\]<$])/g, '\\$1')

// ---------------------------------------------------------------- formulas

const SYMBOLS: Record<string, string> = {
  '∑': '\\sum', '∏': '\\prod', '∫': '\\int', '∞': '\\infty', '±': '\\pm', '×': '\\times', '⋅': '\\cdot', '·': '\\cdot', '÷': '\\div', '≤': '\\le', '≥': '\\ge', '≠': '\\ne', '≈': '\\approx',
  '→': '\\to', '⇒': '\\Rightarrow', '⇔': '\\Leftrightarrow', '∈': '\\in', '∂': '\\partial', '∇': '\\nabla', '√': '\\sqrt{}', '−': '-', 'α': '\\alpha', 'β': '\\beta', 'γ': '\\gamma', 'δ': '\\delta',
  'ε': '\\varepsilon', 'θ': '\\theta', 'λ': '\\lambda', 'μ': '\\mu', 'π': '\\pi', 'ρ': '\\rho', 'σ': '\\sigma', 'τ': '\\tau', 'φ': '\\varphi', 'ω': '\\omega', 'Δ': '\\Delta', 'Σ': '\\Sigma', 'Ω': '\\Omega',
}
const symbols = (s: string) => [...s].map((c) => (SYMBOLS[c] ? SYMBOLS[c] + ' ' : /[%#&{}$]/.test(c) ? '\\' + c : c)).join('')

function latex(n: Element | undefined): string {
  if (!n) return ''
  const all = (e: Element | undefined) => children(e).map(latex).join('')
  const part = (name: string) => all(child(n, name)).trim()
  const pr = (name: string, key: string) => child(child(n, name), key)
  switch (n.localName) {
    case 'r': return symbols(children(n, 't').map((t) => t.textContent ?? '').join(''))
    case 'f': return `\\frac{${part('num')}}{${part('den')}}`
    case 'sSup': return `{${part('e')}}^{${part('sup')}}`
    case 'sSub': return `{${part('e')}}_{${part('sub')}}`
    case 'sSubSup': return `{${part('e')}}_{${part('sub')}}^{${part('sup')}}`
    case 'rad': return part('deg') ? `\\sqrt[${part('deg')}]{${part('e')}}` : `\\sqrt{${part('e')}}`
    case 'nary': {
      const sign = symbols(attr(pr('naryPr', 'chr'), 'val') || '∫').trim()
      return `${sign}${part('sub') ? `_{${part('sub')}}` : ''}${part('sup') ? `^{${part('sup')}}` : ''} ${part('e')}`
    }
    case 'd': {
      const side = (key: string, normal: string) => {
        const c = pr('dPr', key)
        const v = c ? attr(c, 'val') : normal
        return !v ? '.' : /[{}]/.test(v) ? '\\' + v : v
      }
      return `\\left${side('begChr', '(')}${children(n, 'e').map(all).join(', ')}\\right${side('endChr', ')')}`
    }
    case 'm': return `\\begin{matrix}${children(n, 'mr').map((r) => children(r, 'e').map(all).join(' & ')).join(' \\\\ ')}\\end{matrix}`
    case 'func': {
      const name = part('fName')
      return `${/^(sin|cos|tan|log|ln|exp|lim|min|max|det)$/.test(name) ? '\\' + name : name} ${part('e')}`
    }
    case 'limLow': return `${/^(lim|min|max)$/.test(part('e')) ? '\\' + part('e') : part('e')}_{${part('lim')}}`
    case 'bar': return `\\overline{${part('e')}}`
    case 'acc': return `\\hat{${part('e')}}`
    default: return /Pr$/.test(n.localName) ? '' : all(n)
  }
}

// ---------------------------------------------------------------- text

interface Piece { text: string; bold?: boolean; italic?: boolean; strike?: boolean; raw?: boolean; link?: string }

/** Word cuts text into many runs; equal ones are joined, so that "**a****b**" cannot happen. */
function join(pieces: Piece[]): string {
  const same = (a: Piece, b: Piece) => !a.raw && !b.raw && !!a.bold === !!b.bold && !!a.italic === !!b.italic && !!a.strike === !!b.strike && a.link === b.link
  const merged: Piece[] = []
  for (const p of pieces) {
    const last = merged[merged.length - 1]
    if (last && same(last, p)) last.text += p.text
    else merged.push({ ...p })
  }
  return merged.map((p) => {
    if (p.raw) return p.text
    const body = p.text.trim()
    if (!body) return p.text
    const at = p.text.indexOf(body)
    const before = p.text.slice(0, at)
    const after = p.text.slice(at + body.length)
    const mark = (p.strike ? '~~' : '') + (p.bold ? '**' : '') + (p.italic ? '*' : '')
    let s = mark + escape(body) + [...mark].reverse().join('')
    if (p.link) s = `[${s}](${p.link.replace(/[\s()<>]/g, encodeURIComponent)})`
    return before + s + after
  }).join('')
}

const utf8 = new TextDecoder()

export interface WordFile {
  note: ImportNote
  /** path as in the marker → picture */
  images: Map<string, Uint8Array>
}

export function readWord(name: string, files: Record<string, Uint8Array>): WordFile {
  const xml = (path: string) => (files[path] ? new DOMParser().parseFromString(utf8.decode(files[path]), 'text/xml').documentElement : null)
  const root = xml('word/document.xml')
  const body = child(root, 'body')
  if (!body) throw new Error(`${name}: no text`)

  const links = new Map(children(xml('word/_rels/document.xml.rels')).map((r) => [attr(r, 'Id'), { target: attr(r, 'Target'), outside: attr(r, 'TargetMode') === 'External' }]))
  const headings = new Map<string, number>()
  const listStyles = new Map<string, Element>()
  const styleLevels = new Map<string, number>() // "List Bullet 2" is a list inside a list
  for (const s of children(xml('word/styles.xml'), 'style')) {
    const id = attr(s, 'styleId')
    const level = attr(child(s, 'name'), 'val').match(/^heading (\d)$/i)?.[1]
    if (level) headings.set(id, Number(level))
    else if (/^title$/i.test(attr(child(s, 'name'), 'val'))) headings.set(id, 1)
    const num = child(child(s, 'pPr'), 'numPr')
    if (num && !level) listStyles.set(id, num)
    const depth = attr(child(s, 'name'), 'val').match(/^list (?:bullet|number) (\d)$/i)?.[1]
    if (depth) styleLevels.set(id, Number(depth) - 1)
  }
  const numbering = xml('word/numbering.xml')
  const abstract = new Map(children(numbering, 'abstractNum').map((a) => [attr(a, 'abstractNumId'), a]))
  const lists = new Map(children(numbering, 'num').map((n) => [attr(n, 'numId'), abstract.get(attr(child(n, 'abstractNumId'), 'val'))]))
  const numbered = (id: string, level: number) => {
    const lvl = children(lists.get(id), 'lvl').find((l) => Number(attr(l, 'ilvl')) === level)
    return !['bullet', 'none', ''].includes(attr(child(lvl, 'numFmt'), 'val'))
  }

  const images = new Map<string, Uint8Array>()
  const picture = (id: string): Piece[] => {
    const target = links.get(id)
    if (!target || target.outside) return []
    const path = target.target.startsWith('/') ? target.target.slice(1) : `word/${target.target}`
    if (!files[path] || !/\.(png|jpe?g|gif|webp)$/i.test(path)) return [] // old Windows drawings cannot be shown
    const key = `${name}/${path}`
    images.set(key, files[path])
    return [{ raw: true, text: `![](${marker(key)})` }]
  }

  const inline = (n: Element, link?: string): Piece[] =>
    children(n).flatMap((c): Piece[] => {
      switch (c.localName) {
        case 'r': {
          const pr = child(c, 'rPr')
          const style = { bold: on(child(pr, 'b')), italic: on(child(pr, 'i')), strike: on(child(pr, 'strike')), link }
          return children(c).flatMap((x): Piece[] => {
            switch (x.localName) {
              case 't': return [{ ...style, text: x.textContent ?? '' }]
              case 'tab': return [{ ...style, text: ' ' }]
              case 'noBreakHyphen': return [{ ...style, text: '-' }]
              case 'br': return attr(x, 'type') === 'page' ? [] : [{ raw: true, text: '\\\n' }]
              case 'drawing': case 'pict': case 'object': case 'AlternateContent': return drawings(x)
              default: return []
            }
          })
        }
        case 'hyperlink': {
          const to = links.get(attr(c, 'id'))
          return inline(c, to?.outside && /^(https?|mailto):/i.test(to.target) ? to.target : undefined)
        }
        case 'oMath': return latex(c).trim() ? [{ raw: true, text: `$${latex(c).trim()}$` }] : []
        case 'oMathPara': return children(c, 'oMath').map((m) => ({ raw: true, text: `$${latex(m).trim()}$` }))
        case 'del': case 'moveFrom': case 'pPr': return [] // changes that were taken out
        default: return inline(c, link)
      }
    })
  const drawings = (n: Element): Piece[] => {
    if (n.localName === 'Fallback') return [] // the same picture again, for older versions
    if (n.localName === 'blip') return picture(attr(n, 'embed'))
    if (n.localName === 'imagedata') return picture(attr(n, 'id'))
    return children(n).flatMap(drawings)
  }

  const out: string[] = []
  let inList = false
  const paragraph = (p: Element) => {
    const pr = child(p, 'pPr')
    const style = attr(child(pr, 'pStyle'), 'val')
    const text = join(inline(p)).trim()
    if (!text) return
    const num = child(pr, 'numPr') ?? listStyles.get(style)
    const id = attr(child(num, 'numId'), 'val')
    const heading = headings.get(style)
    if (!heading && num && id && id !== '0') {
      const level = count(child(num, 'ilvl'), 8) || (styleLevels.get(style) ?? 0)
      if (!inList) out.push('')
      out.push(`${'    '.repeat(level)}${numbered(id, count(child(num, 'ilvl'), 8)) ? '1.' : '-'} ${text.replace(/\n/g, `\n${'    '.repeat(level)}   `)}`)
      inList = true
      return
    }
    inList = false
    if (heading) out.push('', `${'#'.repeat(Math.min(6, heading))} ${text.replace(/\\\n/g, ' ')}`)
    // "1. " or "# " typed by hand stays what it is, a "-" becomes a list
    else out.push('', text.replace(/^(\d+)([.)])(\s)/, '$1\\$2$3').replace(/^([#+>])/, '\\$1'))
  }
  const table = (t: Element) => {
    const cell = (c: Element): string => blocks(c).map((p) => join(inline(p)).trim().replace(/\\\n/g, ' ')).filter(Boolean).join(' ').replace(/\|/g, '\\|')
    const rows = children(t, 'tr').map((r) => children(r, 'tc').flatMap((c) => [cell(c), ...Array<string>(Math.max(1, count(child(child(c, 'tcPr'), 'gridSpan'), 63)) - 1).fill('')]))
    const width = Math.max(0, ...rows.map((r) => r.length))
    if (!width) return
    const line = (r: string[]) => `| ${Array.from({ length: width }, (_, i) => r[i] ?? '').join(' | ')} |`
    out.push('', line(rows[0]), `|${' --- |'.repeat(width)}`, ...rows.slice(1).map(line))
    inList = false
  }
  /** Paragraphs of a cell, also those of tables inside it. */
  const blocks = (n: Element): Element[] => children(n).flatMap((c) => (c.localName === 'p' ? [c] : /Pr$/.test(c.localName) ? [] : blocks(c)))
  const walk = (n: Element) => {
    for (const c of children(n)) {
      if (c.localName === 'p') paragraph(c)
      else if (c.localName === 'tbl') table(c)
      else if (c.localName === 'sdt') {
        // the table of contents of Word is not needed: Synapse links headings itself
        if (!/table of contents/i.test(attr(child(child(child(c, 'sdtPr'), 'docPartObj'), 'docPartGallery'), 'val'))) walk(child(c, 'sdtContent') ?? c)
      } else if (/^(ins|moveTo|customXml|smartTag)$/.test(c.localName)) walk(c)
    }
  }
  walk(body)
  const markdown = out.join('\n').replace(/\n{3,}/g, '\n\n').trim() + '\n'
  return { note: { folder: '', title: name.split('/').pop()!.replace(/\.docx$/i, ''), markdown }, images }
}

