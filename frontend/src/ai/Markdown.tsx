import { Fragment, type ReactNode } from 'react'
import MathText from '../components/MathText'

/** Renders the numbers of a "[1, 2]" in the text, e.g. as links to sources. */
export type Cite = (numbers: number[]) => ReactNode

/**
 * Small, safe Markdown renderer for streamed AI answers (no HTML is ever
 * injected): headings, lists, quotes, code blocks, **bold**, *italic*,
 * `code`, [[wikilinks]] and $math$.
 */
export default function Markdown({ text, onLink, cite }: { text: string; onLink?: (title: string) => void; cite?: Cite }) {
  const blocks: ReactNode[] = []
  const lines = text.replace(/\r/g, '').split('\n')
  let i = 0
  while (i < lines.length) {
    const line = lines[i]
    if (/^```/.test(line)) {
      const body: string[] = []
      i++
      while (i < lines.length && !/^```/.test(lines[i])) body.push(lines[i++])
      i++
      blocks.push(<pre key={i}><code>{body.join('\n')}</code></pre>)
      continue
    }
    const h = line.match(/^(#{1,4})\s+(.*)/)
    if (h) {
      const level = Math.min(h[1].length + 2, 6)
      const Tag = `h${level}` as 'h3'
      blocks.push(<Tag key={i}>{inline(h[2], onLink, cite)}</Tag>)
      i++
      continue
    }
    if (/^\s*([-*+]|\d+[.)])\s+/.test(line)) {
      const ordered = /^\s*\d/.test(line)
      const items: string[] = []
      while (i < lines.length && /^\s*([-*+]|\d+[.)])\s+/.test(lines[i])) items.push(lines[i++].replace(/^\s*([-*+]|\d+[.)])\s+/, ''))
      const List = ordered ? 'ol' : 'ul'
      blocks.push(
        <List key={i}>
          {items.map((it, k) => (
            <li key={k}>{inline(it, onLink, cite)}</li>
          ))}
        </List>,
      )
      continue
    }
    if (/^>\s?/.test(line)) {
      const body: string[] = []
      while (i < lines.length && /^>\s?/.test(lines[i])) body.push(lines[i++].replace(/^>\s?/, ''))
      blocks.push(<blockquote key={i}>{inline(body.join(' '), onLink, cite)}</blockquote>)
      continue
    }
    if (!line.trim()) {
      i++
      continue
    }
    const para: string[] = []
    while (i < lines.length && lines[i].trim() && !/^(#{1,4}\s|```|>|\s*([-*+]|\d+[.)])\s)/.test(lines[i])) para.push(lines[i++])
    blocks.push(<p key={i}>{inline(para.join(' '), onLink, cite)}</p>)
  }
  return <div className="md">{blocks}</div>
}

function inline(s: string, onLink?: (title: string) => void, cite?: Cite): ReactNode[] {
  const out: ReactNode[] = []
  const re = /(\*\*[^*]+\*\*|`[^`]+`|\[\[[^\]]+\]\]|\$[^$\n]+\$|\*[^*\s][^*]*\*|\[\d+(?:, \d+)*\])/g
  let last = 0
  let k = 0
  for (const m of s.matchAll(re)) {
    if (m.index! > last) out.push(<Fragment key={k++}>{s.slice(last, m.index)}</Fragment>)
    const t = m[0]
    if (t.startsWith('**')) out.push(<strong key={k++}>{cite ? inline(t.slice(2, -2), onLink, cite) : t.slice(2, -2)}</strong>)
    else if (t.startsWith('`')) out.push(<code key={k++}>{t.slice(1, -1)}</code>)
    else if (t.startsWith('[[')) {
      const title = t.slice(2, -2).split('|')[0]
      out.push(
        <button key={k++} className="md-link" onClick={() => onLink?.(title)}>
          {title}
        </button>,
      )
    } else if (t.startsWith('[')) out.push(<Fragment key={k++}>{cite ? cite(t.slice(1, -1).split(', ').map(Number)) : t}</Fragment>)
    else if (t.startsWith('$')) out.push(<MathText key={k++} text={t} />)
    else out.push(<em key={k++}>{cite ? inline(t.slice(1, -1), onLink, cite) : t.slice(1, -1)}</em>)
    last = m.index! + t.length
  }
  if (last < s.length) out.push(<Fragment key={k++}>{s.slice(last)}</Fragment>)
  return out
}
