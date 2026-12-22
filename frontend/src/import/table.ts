import { csvSeparator, parseCsv } from './csv'
import { fieldToText } from './html'

/**
 * Question/answer lists: copied from Quizlet, exported from Excel or as text from Anki.
 * One card per line, question and answer with something in between.
 */

export type Separator = 'auto' | '\t' | ';' | ',' | '-' | ':'

const HEADER = /^(front|back|frage|antwort|question|answer|term|definition|begriff|vorderseite|rückseite|wort|word|übersetzung|translation|bedeutung|meaning)$/i
const ORDER: Exclude<Separator, 'auto'>[] = ['\t', ';', '-', ',', ':']

/** "Zelle – kleinste Einheit": the dash needs spaces around it, "x-Achse" is one word. */
function splitLine(line: string, sep: Exclude<Separator, 'auto'>): [string, string] | null {
  const m = sep === '-' ? line.match(/^(.+?)\s+[-–—]\s+(.+)$/) : sep === ':' ? line.match(/^([^:]+):\s+(.+)$/) : null
  return m ? [m[1], m[2]] : null
}

function rowsWith(text: string, sep: Exclude<Separator, 'auto'>): { rows: [string, string][]; lines: number } {
  const rows: [string, string][] = []
  let lines = 0
  if (sep === '-' || sep === ':') {
    for (const line of text.split(/\r?\n/)) {
      if (!line.trim()) continue
      lines++
      const r = splitLine(line, sep)
      if (r) rows.push(r)
      else if (rows.length) rows[rows.length - 1][1] += '\n' + line // the answer goes on
    }
  } else {
    for (const cells of parseCsv(text, sep)) {
      lines++
      if (cells.length > 1 && cells[0].trim() && cells[1].trim()) rows.push([cells[0], cells[1]])
      else if (cells.length === 1 && rows.length) rows[rows.length - 1][1] += '\n' + cells[0]
    }
  }
  return { rows, lines }
}

export interface CardTable {
  rows: [string, string][]
  separator: Exclude<Separator, 'auto'> | null
}

export function parseCards(input: string, separator: Separator = 'auto'): CardTable {
  let text = input.replace(/^\uFEFF/, '')
  // the first lines of a text export from Anki: "#separator:tab", "#html:true"
  let html = false
  let wanted = separator
  text = text.replace(/^(#[a-z ]+:.*\r?\n)+/i, (head) => {
    html = /^#html:true/im.test(head)
    const named = head.match(/^#separator:(.+?)\r?$/im)?.[1].toLowerCase()
    const known: Record<string, Separator> = { tab: '\t', semicolon: ';', comma: ',', ';': ';', ',': ',' }
    if (wanted === 'auto' && named && known[named]) wanted = known[named]
    return ''
  })
  let best: { rows: [string, string][]; sep: Exclude<Separator, 'auto'> } | null = null
  for (const sep of wanted === 'auto' ? ORDER : [wanted]) {
    const { rows, lines } = rowsWith(text, sep)
    if (!rows.length || (wanted === 'auto' && rows.length < lines * 0.7)) continue
    best = { rows, sep }
    break
  }
  if (!best) return { rows: [], separator: null }
  const clean = (s: string) => (html ? fieldToText(s).text : s.trim())
  const rows = best.rows.map(([a, b]): [string, string] => [clean(a), clean(b)]).filter(([a, b]) => a && b)
  if (rows.length > 1 && HEADER.test(rows[0][0]) && HEADER.test(rows[0][1])) rows.shift()
  return { rows, separator: best.sep }
}

/** A .csv or .txt that holds cards, and not a table or a text. */
export function isCardFile(name: string, text: string): boolean {
  if (/^#(separator|html|notetype|deck|columns)\b/i.test(text.replace(/^\uFEFF/, ''))) return true
  const sample = text.slice(0, 20_000)
  if (/\.txt$/i.test(name)) {
    const lines = sample.split(/\r?\n/).filter((l) => l.trim())
    return lines.length > 1 && lines.filter((l) => /^[^\t]+\t[^\t]/.test(l)).length >= lines.length * 0.8
  }
  const rows = parseCsv(sample, csvSeparator(sample))
  if (!rows.length) return false
  if (rows[0].length >= 2 && HEADER.test(rows[0][0].trim()) && HEADER.test(rows[0][1].trim())) return true
  return rows.filter((r) => r.length === 2).length >= rows.length * 0.9
}
