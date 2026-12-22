/**
 * Thousands of dots tell nothing and are slow to draw. Above this many notes the graph starts with an overview: one
 * circle for each folder (or topic), and a click goes inside.
 */
export const MANY = 1200
/** More circles than this are no overview any more. */
const CIRCLES = 80

interface Note {
  id: number
  path: string
  group: string
}

export interface Bubble<N> {
  /** Where a click leads: a folder path, or the name of a topic. */
  key: string
  name: string
  notes: N[]
}

export interface Overview<N> {
  bubbles: Bubble<N>[]
  /** Notes shown on their own: they lie directly in the folder that is open. */
  single: N[]
  /** How many are not shown at all, because even this folder alone has too many. */
  left: number
}

/** The `max` notes with the most connections. */
function best<N extends Note>(notes: N[], degree: Map<number, number>, max: number): N[] {
  if (notes.length <= max) return notes
  return [...notes].sort((a, b) => (degree.get(b.id) ?? 0) - (degree.get(a.id) ?? 0) || a.id - b.id).slice(0, max)
}

/** What to show of `notes` inside of `open` ('' = everything), gathered `by` folder, by their group (topic) or not at all. */
export function overview<N extends Note>(notes: N[], by: 'folder' | 'group' | 'none', open: string, degree: Map<number, number>, max = MANY): Overview<N> {
  if (by === 'none') {
    const single = best(notes, degree, max)
    return { bubbles: [], single, left: notes.length - single.length }
  }
  if (by === 'group') {
    const inside = open ? notes.filter((n) => n.group === open) : notes
    if (open || inside.length <= max) {
      const single = best(inside, degree, max)
      return { bubbles: [], single, left: inside.length - single.length }
    }
    const groups = new Map<string, N[]>()
    for (const n of inside) {
      const g = groups.get(n.group)
      if (g) g.push(n)
      else groups.set(n.group, [n])
    }
    const all = [...groups].map(([key, own]) => ({ key, name: key, notes: own })).sort((a, b) => b.notes.length - a.notes.length)
    return { bubbles: all.slice(0, CIRCLES), single: [], left: all.slice(CIRCLES).reduce((sum, b) => sum + b.notes.length, 0) }
  }

  let folder = open
  for (;;) {
    const start = folder ? folder + '/' : ''
    const inside = notes.filter((n) => n.path.startsWith(start))
    if (inside.length <= max) return { bubbles: [], single: inside, left: 0 }
    const direct: N[] = []
    const folders = new Map<string, N[]>()
    for (const n of inside) {
      const slash = n.path.indexOf('/', start.length)
      if (slash < 0) {
        direct.push(n)
        continue
      }
      const key = n.path.slice(0, slash)
      const own = folders.get(key)
      if (own) own.push(n)
      else folders.set(key, [n])
    }
    // everything is in one folder: a single circle would say nothing
    if (!direct.length && folders.size === 1) {
      folder = [...folders.keys()][0]
      continue
    }
    const all = [...folders].map(([key, own]) => ({ key, name: key.slice(start.length), notes: own })).sort((a, b) => b.notes.length - a.notes.length)
    const bubbles = all.slice(0, CIRCLES)
    const single = best(direct, degree, max)
    return { bubbles, single, left: direct.length - single.length + all.slice(CIRCLES).reduce((sum, b) => sum + b.notes.length, 0) }
  }
}

/** Of the lines between circles only the strongest of each one: nearly everything is connected to everything. */
export function strongest<L extends { source: number; target: number; count: number }>(lines: L[], each = 3): L[] {
  const used = new Map<number, number>()
  const busy = (id: number) => id < 0 && (used.get(id) ?? 0) >= each
  return [...lines]
    .sort((a, b) => b.count - a.count)
    .filter((l) => {
      if (busy(l.source) && busy(l.target)) return false
      for (const id of [l.source, l.target]) used.set(id, (used.get(id) ?? 0) + 1)
      return true
    })
}
