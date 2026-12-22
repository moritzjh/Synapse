/** Whether a quote at the start of a cell is ever closed. If not, it is just a character and must not swallow the rest. */
function closed(src: string, at: number, sep: string): boolean {
  for (let i = src.indexOf('"', at + 1); i >= 0; i = src.indexOf('"', i + 1)) {
    if (src[i + 1] === '"') i++
    else return i + 1 >= src.length || [sep, '\n', '\r', ' '].includes(src[i + 1])
  }
  return false
}

/** Splits text into rows and cells; cells in quotes may contain the separator and line breaks. */
export function parseCsv(text: string, sep = ','): string[][] {
  const rows: string[][] = []
  let row: string[] = []
  let cell = ''
  let quoted = false
  const src = text.replace(/^\uFEFF/, '')
  for (let i = 0; i < src.length; i++) {
    const c = src[i]
    if (quoted) {
      if (c === '"' && src[i + 1] === '"') {
        cell += '"'
        i++
      } else if (c === '"') quoted = false
      else cell += c
    } else if (c === '"' && !cell && closed(src, i, sep)) quoted = true
    else if (c === sep) {
      row.push(cell)
      cell = ''
    } else if (c === '\n' || c === '\r') {
      if (c === '\r' && src[i + 1] === '\n') i++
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
  return rows.filter((r) => r.some((c) => c.trim()))
}

/** Excel writes ";" in some languages, "," in others. */
export function csvSeparator(text: string): string {
  const first = text.replace(/^\uFEFF/, '').split(/\r?\n/).slice(0, 5).join('\n').replace(/"[^"]*"/g, '')
  const count = (c: string) => first.split(c).length
  return ['\t', ';', ','].reduce((a, b) => (count(b) > count(a) ? b : a), ',')
}
