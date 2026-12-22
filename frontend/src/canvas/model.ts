/**
 * A canvas in the open JSON Canvas format (jsoncanvas.org, 1.0), the one of Obsidian. What is not known
 * here, whole cards or single fields, is kept as it is and written back.
 */
export type Side = 'top' | 'right' | 'bottom' | 'left'
export const SIDES: Side[] = ['top', 'right', 'bottom', 'left']

export interface Rect {
  x: number
  y: number
  width: number
  height: number
}

export interface CardNode extends Rect {
  id: string
  type: string
  color?: string
  /** type text */
  text?: string
  /** type file: path in the vault, and "#Heading" of a note */
  file?: string
  subpath?: string
  /** type link */
  url?: string
  /** type group */
  label?: string
  [other: string]: unknown
}

export interface Arrow {
  id: string
  fromNode: string
  toNode: string
  fromSide?: Side
  toSide?: Side
  /** 'none' if missing */
  fromEnd?: string
  /** 'arrow' if missing */
  toEnd?: string
  color?: string
  label?: string
  [other: string]: unknown
}

export interface Board {
  /** all fields of the file; `nodes` and `edges` here are not used */
  rest: Record<string, unknown>
  /** including things that are no proper cards, see cardsOf() */
  nodes: unknown[]
  edges: unknown[]
}

export const newId = () => [...crypto.getRandomValues(new Uint8Array(8))].map((b) => b.toString(16).padStart(2, '0')).join('')

export const EMPTY: Board = { rest: {}, nodes: [], edges: [] }

/** null if the text is not a canvas. */
export function parseBoard(text: string): Board | null {
  if (!text.trim()) return EMPTY
  try {
    const j = JSON.parse(text)
    if (!j || typeof j !== 'object' || Array.isArray(j)) return null
    const { nodes = [], edges = [] } = j
    return Array.isArray(nodes) && Array.isArray(edges) ? { rest: j, nodes, edges } : null
  } catch {
    return null
  }
}

export const boardText = (b: Board) => JSON.stringify({ ...b.rest, nodes: b.nodes, edges: b.edges })

const isObject = (v: unknown): v is Record<string, unknown> => !!v && typeof v === 'object' && !Array.isArray(v)

/** The cards that can be shown: an id of their own, a place and a size. */
export function cardsOf(b: Board): CardNode[] {
  const seen = new Set<string>()
  return b.nodes.filter((n): n is CardNode => {
    if (!isObject(n) || typeof n.id !== 'string' || seen.has(n.id)) return false
    if (![n.x, n.y, n.width, n.height].every((v) => typeof v === 'number' && Math.abs(v) < 1e7) || Number(n.width) <= 0 || Number(n.height) <= 0) return false
    seen.add(n.id)
    return true
  })
}

export function arrowsOf(b: Board, cards: Map<string, CardNode>): Arrow[] {
  const seen = new Set<string>()
  return b.edges.filter((e): e is Arrow => {
    if (!isObject(e) || typeof e.id !== 'string' || seen.has(e.id) || !cards.has(String(e.fromNode)) || !cards.has(String(e.toNode))) return false
    seen.add(e.id)
    return true
  })
}

const idOf = (v: unknown) => (isObject(v) && typeof v.id === 'string' ? v.id : null)

export function patchNodes(b: Board, patches: Map<string, Partial<CardNode>>): Board {
  return { ...b, nodes: b.nodes.map((n) => (patches.has(idOf(n) ?? '') ? without({ ...(n as object), ...patches.get(idOf(n)!) }) : n)) }
}
export function patchEdge(b: Board, id: string, patch: Partial<Arrow>): Board {
  return { ...b, edges: b.edges.map((e) => (idOf(e) === id ? without({ ...(e as object), ...patch }) : e)) }
}
/** A field set to undefined is taken out. */
function without(o: object) {
  return Object.fromEntries(Object.entries(o).filter(([, v]) => v !== undefined))
}

/** Takes out cards and arrows, and the arrows that would hang in the air. */
export function removeItems(b: Board, ids: Set<string>): Board {
  const gone = (id: unknown) => typeof id === 'string' && ids.has(id)
  return {
    ...b,
    nodes: b.nodes.filter((n) => !gone(idOf(n))),
    edges: b.edges.filter((e) => !gone(idOf(e)) && !(isObject(e) && (gone(e.fromNode) || gone(e.toNode)))),
  }
}

/** Groups lie under everything else, so they are put at the beginning. */
export function addItems(b: Board, nodes: CardNode[], edges: Arrow[] = []): Board {
  return { ...b, nodes: [...nodes.filter((n) => n.type === 'group'), ...b.nodes, ...nodes.filter((n) => n.type !== 'group')], edges: [...b.edges, ...edges] }
}

/** The same cards again, a little further, with new ids. */
export function copyItems(nodes: CardNode[], edges: Arrow[], dx: number, dy: number) {
  const ids = new Map(nodes.map((n) => [n.id, newId()]))
  return {
    nodes: nodes.map((n) => ({ ...n, id: ids.get(n.id)!, x: Math.round(n.x + dx), y: Math.round(n.y + dy) })),
    edges: edges.filter((e) => ids.has(e.fromNode) && ids.has(e.toNode)).map((e) => ({ ...e, id: newId(), fromNode: ids.get(e.fromNode)!, toNode: ids.get(e.toNode)! })),
  }
}

// ---- two people, or two programs, changed the same canvas ----------------------------------

const same = (a: unknown, b: unknown) => a === b || JSON.stringify(a) === JSON.stringify(b)

function mergeList(base: unknown[], mine: unknown[], theirs: unknown[]): { list: unknown[]; conflict: boolean } {
  const index = (list: unknown[]) => new Map(list.filter((x) => idOf(x) !== null).map((x) => [idOf(x)!, x]))
  const b = index(base), m = index(mine), th = index(theirs)
  let conflict = false
  const list: unknown[] = []
  for (const item of theirs) {
    const id = idOf(item)
    if (id === null) list.push(item)
    else if (!b.has(id) && !m.has(id)) list.push(item) // new there
    else if (!m.has(id)) {
      if (!same(item, b.get(id))) list.push(item) // deleted here but changed there: rather keep it
    } else if (same(m.get(id), b.get(id))) list.push(item)
    else {
      if (!same(item, b.get(id)) && !same(item, m.get(id))) conflict = true
      list.push(m.get(id))
    }
  }
  for (const item of mine) {
    const id = idOf(item)
    if (id === null || th.has(id)) continue
    if (!b.has(id) || !same(item, b.get(id))) list.push(item) // new here, or deleted there but changed here
  }
  return { list, conflict }
}

/** Both sides' changes since `base`. `conflict`: the same card was changed on both; mine is in the result. */
export function mergeBoards(base: Board, mine: Board, theirs: Board): { board: Board; conflict: boolean } {
  const nodes = mergeList(base.nodes, mine.nodes, theirs.nodes), edges = mergeList(base.edges, mine.edges, theirs.edges)
  return { board: { rest: theirs.rest, nodes: nodes.list, edges: edges.list }, conflict: nodes.conflict || edges.conflict }
}

// ---- geometry ------------------------------------------------------------------------------

export const GRID = 20

export function boundsOf(rects: Rect[]): Rect | null {
  if (!rects.length) return null
  const x = Math.min(...rects.map((r) => r.x)), y = Math.min(...rects.map((r) => r.y))
  return { x, y, width: Math.max(...rects.map((r) => r.x + r.width)) - x, height: Math.max(...rects.map((r) => r.y + r.height)) - y }
}
export const touches = (a: Rect, b: Rect) => a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height
export const inside = (outer: Rect, r: Rect) => r.x >= outer.x && r.y >= outer.y && r.x + r.width <= outer.x + outer.width && r.y + r.height <= outer.y + outer.height
export const holds = (r: Rect, x: number, y: number) => x >= r.x && x <= r.x + r.width && y >= r.y && y <= r.y + r.height

/** `ids` plus everything that lies in the groups among them. */
export function withContents(cards: CardNode[], ids: Iterable<string>): Set<string> {
  const out = new Set(ids)
  for (const g of cards) if (g.type === 'group' && out.has(g.id)) for (const c of cards) if (c !== g && inside(g, c)) out.add(c.id)
  return out
}

export interface Snap {
  dx: number
  dy: number
  /** lines to show: x or y in canvas units */
  lines: { x?: number; y?: number }[]
}

/** Pulls a moved box to the edges and middles of others nearby, else to the grid. */
export function snapMove(box: Rect, others: Rect[], reach: number): Snap {
  const near = (own: number[], points: (r: Rect) => number[]) => {
    let best: { d: number; at: number } | null = null
    for (const r of others) for (const p of points(r)) for (const o of own) if (Math.abs(p - o) <= reach && (!best || Math.abs(p - o) < Math.abs(best.d))) best = { d: p - o, at: p }
    return best as { d: number; at: number } | null
  }
  const x = near([box.x, box.x + box.width / 2, box.x + box.width], (r) => [r.x, r.x + r.width / 2, r.x + r.width])
  const y = near([box.y, box.y + box.height / 2, box.y + box.height], (r) => [r.y, r.y + r.height / 2, r.y + r.height])
  return {
    dx: x ? x.d : Math.round(box.x / GRID) * GRID - box.x,
    dy: y ? y.d : Math.round(box.y / GRID) * GRID - box.y,
    lines: [...(x ? [{ x: x.at }] : []), ...(y ? [{ y: y.at }] : [])],
  }
}

export interface Point {
  x: number
  y: number
}

export const sidePoint = (r: Rect, side: Side): Point =>
  side === 'top' ? { x: r.x + r.width / 2, y: r.y }
  : side === 'bottom' ? { x: r.x + r.width / 2, y: r.y + r.height }
  : side === 'left' ? { x: r.x, y: r.y + r.height / 2 }
  : { x: r.x + r.width, y: r.y + r.height / 2 }

const DIRECTION: Record<Side, Point> = { top: { x: 0, y: -1 }, right: { x: 1, y: 0 }, bottom: { x: 0, y: 1 }, left: { x: -1, y: 0 } }

export function nearestSide(r: Rect, p: Point): Side {
  return SIDES.reduce((best, s) => (Math.hypot(sidePoint(r, s).x - p.x, sidePoint(r, s).y - p.y) < Math.hypot(sidePoint(r, best).x - p.x, sidePoint(r, best).y - p.y) ? s : best))
}

const center = (r: Rect): Point => ({ x: r.x + r.width / 2, y: r.y + r.height / 2 })
const known = (s: unknown): s is Side => SIDES.includes(s as Side)

export interface Curve {
  d: string
  from: Point
  to: Point
  /** direction in which the ends point, for the arrow heads (radians) */
  fromAngle: number
  toAngle: number
  middle: Point
}

/** A soft curve from side to side. Without sides in the file the nearest ones are taken. */
export function curveOf(e: Pick<Arrow, 'fromSide' | 'toSide'>, a: Rect, b: Rect): Curve {
  const s1 = known(e.fromSide) ? e.fromSide : nearestSide(a, center(b)), s2 = known(e.toSide) ? e.toSide : nearestSide(b, center(a))
  return curveBetween(sidePoint(a, s1), DIRECTION[s1], sidePoint(b, s2), DIRECTION[s2])
}

export function curveBetween(p: Point, d1: Point, q: Point, d2: Point): Curve {
  const bend = Math.min(160, Math.max(30, Math.hypot(q.x - p.x, q.y - p.y) / 2.4))
  const c1 = { x: p.x + d1.x * bend, y: p.y + d1.y * bend }, c2 = { x: q.x + d2.x * bend, y: q.y + d2.y * bend }
  return {
    d: `M${p.x} ${p.y}C${c1.x} ${c1.y} ${c2.x} ${c2.y} ${q.x} ${q.y}`,
    from: p,
    to: q,
    fromAngle: Math.atan2(-d1.y, -d1.x),
    toAngle: Math.atan2(-d2.y, -d2.x),
    middle: { x: (p.x + 3 * c1.x + 3 * c2.x + q.x) / 8, y: (p.y + 3 * c1.y + 3 * c2.y + q.y) / 8 },
  }
}

/** Next card in reading order, for the Tab key. */
export function nextCard(cards: CardNode[], current: string | null, back: boolean): CardNode | null {
  const order = [...cards].sort((a, b) => a.y - b.y || a.x - b.x)
  const at = order.findIndex((c) => c.id === current)
  if (at < 0) return order[back ? order.length - 1 : 0] ?? null
  return order[at + (back ? -1 : 1)] ?? null
}

/** Color of the file as CSS: "1" to "6" are fixed names, anything else must be a hex value. */
export const COLORS = ['1', '2', '3', '4', '5', '6']
export function colorOf(c: unknown): string | undefined {
  if (typeof c !== 'string') return undefined
  if (COLORS.includes(c)) return `var(--cv-${c})`
  return /^#[0-9a-f]{3,8}$/i.test(c) ? c : undefined
}
