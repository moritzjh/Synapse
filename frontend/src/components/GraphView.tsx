import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import ForceGraph2D, { type ForceGraphMethods } from 'react-force-graph-2d'
import { forceCollide, forceX, forceY } from 'd3-force'
import { api, cardApi, type Exam, type GraphData, type NoteMastery } from '../api'
import { daysUntil } from './daily'
import { Icon } from './Icons'
import GraphPanel from './graph/GraphPanel'
import { useMedia } from '../useMedia'
import { locale, t } from '../i18n'
import { topics } from './graph/topics'
import { MANY, overview, strongest } from './graph/overview'
import { hull, loadSettings, matchesGroup, mix, palette, saveSettings, withAlpha, type Palette, type Settings, type Status } from './graph/settings'

interface GNode {
  id: number
  title: string
  path: string
  group: string
  color: string
  degree: number
  status: Status
  cards: number
  /** A folder or topic of the overview: what is inside. */
  bubble?: { key: string; notes: number[] }
  x?: number
  y?: number
  vx?: number
  vy?: number
}

interface GLink {
  source: number | GNode
  target: number | GNode
  kind: 'link' | 'semantic' | 'child'
  weight: number
  /** Between two folders of the overview: how many connections this line stands for. */
  count?: number
}

// Group names are identifiers (stored in settings.hiddenGroups) – translate only for display.
const ROOT_GROUP = 'Ohne Ordner'
const NOTES_GROUP = 'Notizen'
const NO_TOPIC = 'Ohne Thema'
const TOPIC = 'topic:' // keeps a topic named after a note apart from a folder of the same name
const groupLabel = (g: string) => (g === ROOT_GROUP || g === NOTES_GROUP || g === NO_TOPIC ? t(g) : g.startsWith(TOPIC) ? g.slice(TOPIC.length) : g)
const hasRegion = (g: string) => g !== ROOT_GROUP && g !== NOTES_GROUP && g !== NO_TOPIC
const REGION_PAD = 26
const idOf = (v: number | GNode) => (typeof v === 'object' ? v.id : v)
const FONT = 'Inter, ui-sans-serif, system-ui, sans-serif'

const STATUS_ORDER: Status[] = ['strong', 'fading', 'weak', 'new', 'none']
const STATUS_LABEL: Record<Status, string> = {
  strong: t('Sitzt'),
  fading: t('Lässt nach'),
  weak: t('Fast vergessen'),
  new: t('Noch nicht gelernt'),
  none: t('Keine Karten'),
}

/** What is known of all these notes together. */
function together(rows: (NoteMastery | undefined)[]): Pick<NoteMastery, 'cards' | 'new' | 'retention'> {
  const sum = { cards: 0, new: 0, retention: 0 }
  for (const m of rows) {
    if (!m) continue
    sum.cards += m.cards
    sum.new += m.new
    sum.retention += m.retention * (m.cards - m.new)
  }
  return { ...sum, retention: sum.retention / Math.max(1, sum.cards - sum.new) }
}

/** Mean recall probability of a note's studied cards → a status. */
function statusOf(m: Pick<NoteMastery, 'cards' | 'new' | 'retention'> | undefined): Status {
  if (!m || !m.cards) return 'none'
  if (m.new === m.cards) return 'new'
  return m.retention >= 0.9 ? 'strong' : m.retention >= 0.75 ? 'fading' : 'weak'
}

/** Folder a note belongs to for colouring: top level, or top level + one subfolder. */
function folderOf(path: string, depth: 1 | 2) {
  const parts = path.split('/').slice(0, -1)
  return parts.length ? parts.slice(0, depth).join(' / ') : ROOT_GROUP
}

interface Props {
  focus?: number
  onOpen: (id: number) => void
  onFocus: (id?: number) => void
  onStudy: (path: string, name: string) => void
  exams: Exam[]
}

const DAY = 86_400_000
const dayFmt = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'short', year: 'numeric' })

export default function GraphView({ focus, onOpen, onFocus, onStudy, exams }: Props) {
  const [raw, setRaw] = useState<GraphData | null>(null)
  const [mastery, setMastery] = useState<Map<number, NoteMastery>>(new Map())
  const [settings, setSettings] = useState<Settings>(loadSettings)
  const [panel, setPanel] = useState(false)
  const [query, setQuery] = useState('')
  const [hover, setHover] = useState<number | null>(null)
  const [tip, setTip] = useState<{ x: number; y: number } | null>(null)
  const [reveal, setReveal] = useState<number | null>(null) // time-lapse: number of notes shown
  const box = useRef<HTMLDivElement>(null)
  const fg = useRef<ForceGraphMethods<GNode, GLink> | undefined>(undefined)
  const [size, setSize] = useState({ w: 800, h: 600 })
  const fitted = useRef(false)
  const alpha = useRef(new Map<number, number>()) // animated per-node emphasis 0..1
  const prevNodes = useRef<GNode[]>([])
  const cssTheme = useMedia('(prefers-color-scheme: dark)')
  // eslint-disable-next-line react-hooks/exhaustive-deps
  const pal: Palette = useMemo(() => palette(getComputedStyle(document.documentElement)), [cssTheme])
  const view = useMemo(() => {
    if (settings.view !== 'auto') return settings.view
    const nodes = raw?.nodes ?? []
    return nodes.filter((n) => !n.path.includes('/')).length > nodes.length / 2 ? 'topics' : 'folders'
  }, [settings.view, raw])
  const byMastery = view === 'mastery'
  const [inside, setInside] = useState('') // the folder or topic of the overview that is open
  const [insideOf, setInsideOf] = useState(view)
  if (insideOf !== view) {
    setInsideOf(view)
    setInside('')
  }

  useEffect(() => {
    api.graph().then(setRaw).catch(() => setRaw({ nodes: [], edges: [] }))
  }, [])

  // Time travel: the knowledge view for a day in the future, with or without studying until then.
  const [ahead, setAhead] = useState(0) // days from today
  const [studyMin, setStudyMin] = useState(0) // assumed minutes of studying per day
  const upcoming = useMemo(
    () => exams.map((e) => ({ name: e.name, days: daysUntil(e.date) })).filter((e) => e.days > 0).sort((a, b) => a.days - b.days),
    [exams],
  )
  const horizon = Math.min(365, Math.max(120, ...upcoming.map((e) => e.days + 14)))
  useEffect(() => {
    let cancelled = false
    const timer = setTimeout(
      () => {
        cardApi
          .mastery(ahead ? Date.now() + ahead * DAY : 0, ahead ? studyMin : 0)
          .then((rows) => !cancelled && setMastery(new Map(rows.map((r) => [r.note_id, r]))))
          .catch(() => {})
      },
      ahead ? 120 : 0,
    )
    return () => {
      cancelled = true
      clearTimeout(timer)
    }
  }, [ahead, studyMin])
  useEffect(() => saveSettings(settings), [settings])
  useEffect(() => {
    if (!box.current) return
    const ro = new ResizeObserver(([e]) => setSize({ w: e.contentRect.width, h: e.contentRect.height }))
    ro.observe(box.current)
    return () => ro.disconnect()
  }, [])

  const set = useCallback(<K extends keyof Settings>(k: K, v: Settings[K]) => setSettings((s) => ({ ...s, [k]: v })), [])

  // ---- groups & colours --------------------------------------------------------------

  // "Auto": colour by subfolder when most notes live in one top-level folder (e.g. everything under "Uni").
  const depth: 1 | 2 = useMemo(() => {
    if (settings.colorDepth !== 0) return settings.colorDepth
    const nodes = raw?.nodes ?? []
    const counts = new Map<string, number>()
    for (const n of nodes) counts.set(folderOf(n.path, 1), (counts.get(folderOf(n.path, 1)) ?? 0) + 1)
    counts.delete(ROOT_GROUP)
    const filed = [...counts.values()].reduce((a, b) => a + b, 0)
    return filed && Math.max(...counts.values()) / filed > 0.55 ? 2 : 1
  }, [raw, settings.colorDepth])

  const folders = useMemo(
    () =>
      [...new Set((raw?.nodes ?? []).map((n) => folderOf(n.path, depth)))].sort((a, b) =>
        a === ROOT_GROUP ? 1 : b === ROOT_GROUP ? -1 : a.localeCompare(b, locale),
      ),
    [raw, depth],
  )

  // note id → topic name, and the topics by size (the eight largest get a colour)
  const topicOf = useMemo(() => {
    const byId = new Map<number, string>()
    if (view !== 'topics' || !raw) return { byId, names: [] as string[] }
    const titles = new Map(raw.nodes.map((n) => [n.id, n.title.trim() || t('Ohne Titel')]))
    const sizes = new Map<string, number>()
    for (const [id, hub] of topics(raw.nodes.map((n) => n.id), raw.edges)) {
      const name = TOPIC + titles.get(hub)
      byId.set(id, name)
      sizes.set(name, (sizes.get(name) ?? 0) + 1)
    }
    return { byId, names: [...sizes.keys()].sort((a, b) => sizes.get(b)! - sizes.get(a)! || a.localeCompare(b, locale)) }
  }, [raw, view])

  const classify = useCallback(
    (id: number, title: string, path: string): { group: string; color: string } => {
      if (view === 'topics') {
        const group = topicOf.byId.get(id) ?? NO_TOPIC
        const i = topicOf.names.indexOf(group)
        return { group, color: i < 0 || i >= 8 ? pal.muted : pal.series[i] }
      }
      for (const g of settings.groups)
        if (matchesGroup(g, title, path)) return { group: g.query.trim(), color: pal.series[g.color % 8] }
      if (settings.autoGroups) {
        const f = folderOf(path, depth)
        const i = folders.indexOf(f)
        return { group: f, color: f === ROOT_GROUP || i >= 8 ? pal.muted : pal.series[i] }
      }
      return { group: NOTES_GROUP, color: pal.muted }
    },
    [settings.groups, settings.autoGroups, depth, folders, pal, view, topicOf],
  )

  // ---- data -----------------------------------------------------------------------------

  const order = useMemo(
    () => [...(raw?.nodes ?? [])].sort((a, b) => (a.created_at ?? 0) - (b.created_at ?? 0) || a.id - b.id).map((n) => n.id),
    [raw],
  )

  const data = useMemo(() => {
    if (!raw) return { nodes: [] as GNode[], links: [] as GLink[], left: 0 }
    const s = settings
    const hidden = new Set(s.hiddenGroups)
    const shownByTime = reveal !== null ? new Set(order.slice(0, reveal)) : null
    let nodes = raw.nodes
      .map((n) => ({ ...n, ...classify(n.id, n.title, n.path) }))
      .filter((n) => !hidden.has(n.group) && (!shownByTime || shownByTime.has(n.id)))
    let ids = new Set(nodes.map((n) => n.id))

    // subpages: "A/B.md" is the parent of everything in "A/B/"
    const byKey = new Map(raw.nodes.map((n) => [n.path.replace(/\.md$/, ''), n.id]))
    const child = s.subpages
      ? raw.nodes.flatMap((n) => {
          const key = n.path.replace(/\.md$/, '')
          const parent = key.includes('/') ? byKey.get(key.slice(0, key.lastIndexOf('/'))) : undefined
          return parent !== undefined ? [{ source: parent, target: n.id, kind: 'child' as const, weight: 1 }] : []
        })
      : []
    let links = [...raw.edges, ...child].filter(
      (e) =>
        ids.has(e.source) &&
        ids.has(e.target) &&
        (e.kind === 'child' || (e.kind === 'link' ? s.links : s.semantic && e.weight >= s.minSimilarity)),
    )

    if (focus !== undefined && ids.has(focus)) {
      const adj = new Map<number, number[]>()
      for (const l of links) {
        for (const [a, b] of [[l.source, l.target], [l.target, l.source]]) {
          const list = adj.get(a)
          if (list) list.push(b)
          else adj.set(a, [b])
        }
      }
      const keep = new Set([focus])
      let frontier = [focus]
      for (let d = 0; d < s.depth; d++) {
        frontier = frontier.flatMap((id) => adj.get(id) ?? []).filter((id) => !keep.has(id))
        frontier.forEach((id) => keep.add(id))
      }
      nodes = nodes.filter((n) => keep.has(n.id))
      ids = keep
      links = links.filter((l) => keep.has(l.source) && keep.has(l.target))
    }

    const degree = new Map<number, number>()
    for (const l of links) {
      degree.set(l.source, (degree.get(l.source) ?? 0) + 1)
      degree.set(l.target, (degree.get(l.target) ?? 0) + 1)
    }
    if (!s.orphans) nodes = nodes.filter((n) => degree.has(n.id) || n.id === focus)

    const shown = overview(nodes, focus !== undefined ? 'none' : view === 'topics' ? 'group' : 'folder', inside, degree)
    const bubbles = shown.bubbles.map((b, i): GNode => {
      const m = together(b.notes.map((n) => mastery.get(n.id)))
      return { id: -1 - i, title: groupLabel(b.name), path: b.key, group: b.key, color: b.notes[0].color, degree: 0, status: statusOf(m), cards: m.cards, bubble: { key: b.key, notes: b.notes.map((n) => n.id) } }
    })
    if (shown.bubbles.length || shown.left || (inside && focus === undefined)) {
      const place = new Map<number, number>(shown.single.map((n) => [n.id, n.id]))
      for (const b of bubbles) for (const id of b.bubble!.notes) place.set(id, b.id)
      const lines = new Map<string, (typeof links)[number] & { count: number }>()
      degree.clear()
      for (const l of links) {
        const a = place.get(l.source), b = place.get(l.target)
        if (a === undefined || b === undefined || a === b) continue
        const key = a < b ? `${a} ${b}` : `${b} ${a}`
        const known = lines.get(key)
        if (known) known.count++
        else {
          lines.set(key, { ...l, source: a, target: b, kind: a < 0 || b < 0 ? 'link' : l.kind, count: 1 })
          degree.set(a, (degree.get(a) ?? 0) + 1)
          degree.set(b, (degree.get(b) ?? 0) + 1)
        }
      }
      nodes = shown.single
      links = bubbles.length ? strongest([...lines.values()]) : [...lines.values()]
      for (const b of bubbles) b.degree = degree.get(b.id) ?? 0
    }

    // keep positions of nodes that already exist (time-lapse adds nodes without reshuffling)
    const prev = new Map(prevNodes.current.map((n) => [n.bubble?.key ?? n.id, n]))
    for (const b of bubbles) Object.assign(b, { x: prev.get(b.path)?.x, y: prev.get(b.path)?.y })
    return {
      left: shown.left,
      nodes: [...bubbles, ...nodes.map((n): GNode => {
        const p = prev.get(n.id)
        const m = mastery.get(n.id)
        return {
          id: n.id,
          title: n.title.trim() || t('Ohne Titel'),
          path: n.path,
          group: n.group,
          color: n.color,
          degree: degree.get(n.id) ?? 0,
          status: statusOf(m),
          cards: m?.cards ?? 0,
          x: p?.x,
          y: p?.y,
        }
      })],
      links: links.map((l) => ({ ...l })),
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [raw, mastery, settings.hiddenGroups, settings.subpages, settings.links, settings.semantic, settings.minSimilarity, settings.orphans, settings.depth, focus, classify, reveal, order, inside, view])
  prevNodes.current = data.nodes
  const overviewOpen = data.nodes.some((n) => n.bubble)
  const crowded = overviewOpen || data.left > 0

  const neighbors = useMemo(() => {
    const m = new Map<number, Set<number>>()
    for (const l of data.links) {
      const a = idOf(l.source), b = idOf(l.target)
      if (!m.has(a)) m.set(a, new Set())
      if (!m.has(b)) m.set(b, new Set())
      m.get(a)!.add(b)
      m.get(b)!.add(a)
    }
    return m
  }, [data])

  const matches = useMemo(() => {
    const q = query.trim().toLowerCase()
    if (!q) return null
    const found = new Set((raw?.nodes ?? []).filter((n) => n.title.toLowerCase().includes(q)).map((n) => n.id))
    return new Set(data.nodes.filter((n) => (n.bubble ? n.title.toLowerCase().includes(q) || n.bubble.notes.some((id) => found.has(id)) : found.has(n.id) || n.title.toLowerCase().includes(q))).map((n) => n.id))
  }, [query, data, raw])

  const lit = useMemo(() => (hover !== null ? new Set([hover, ...(neighbors.get(hover) ?? [])]) : matches), [hover, neighbors, matches])

  // Folder view: size = how connected a note is. Knowledge view: size = how many cards it holds.
  const radius = (n: GNode) =>
    n.bubble ? Math.min(60, 9 + Math.sqrt(n.bubble.notes.length) * 1.3) : Math.min(13, byMastery ? (n.cards ? 3.2 + Math.sqrt(n.cards) * 1.25 : 2.4) : 2.8 + Math.sqrt(n.degree) * 1.5) * settings.nodeSize

  // ---- forces -----------------------------------------------------------------------------

  useEffect(() => {
    const g = fg.current
    if (!g) return
    const charge = g.d3Force('charge') as unknown as { strength: (v: (n: GNode) => number) => void; distanceMax: (v: number) => void } | undefined
    // unconnected notes push less, so they settle around the rest instead of drifting off
    charge?.strength((n) => -settings.repel * (n.bubble ? 3 : n.degree ? 1 : 0.45))
    charge?.distanceMax(300)
    const link = g.d3Force('link') as unknown as { distance: (v: (l: GLink) => number) => void; strength: (v: number) => void } | undefined
    const size = (v: number | GNode) => (typeof v === 'object' && v.bubble ? radius(v) : 0)
    link?.distance((l) => settings.distance + size(l.source) + size(l.target))
    // in the overview nearly everything is connected: as strong as usual, all circles would be pulled onto one spot
    link?.strength(overviewOpen ? settings.linkForce / 10 : settings.linkForce)
    g.d3Force('collide', forceCollide<GNode>((n) => radius(n) + (n.bubble ? 16 : 7)) as never)
    // drawn to the middle more strongly along the short side, so the graph takes the shape of the window
    const shape = Math.min(1.6, Math.max(0.6, box.current ? box.current.clientHeight / Math.max(1, box.current.clientWidth) : 1))
    const pull = (n: GNode) => (n.degree ? 1 : 2) // nothing else holds an unconnected note
    g.d3Force('x', forceX<GNode>(0).strength((n) => settings.center * shape * pull(n)) as never)
    g.d3Force('y', forceY<GNode>(0).strength((n) => (settings.center / shape) * pull(n)) as never)
    // Notes of one group drift towards their common centre, so regions stay in one piece.
    let nodes: GNode[] = []
    const cluster = Object.assign(
      (a: number) => {
        const c = new Map<string, [number, number, number]>()
        for (const n of nodes) {
          const e = c.get(n.group) ?? [0, 0, 0]
          c.set(n.group, [e[0] + (n.x ?? 0), e[1] + (n.y ?? 0), e[2] + 1])
        }
        const regions = [...c].filter(([g, [, , k]]) => k >= 2 && hasRegion(g)).map(([g, [sx, sy, k]]) => ({ g, x: sx / k, y: sy / k, r: 0, vx: 0, vy: 0 }))
        const own = new Map(regions.map((r) => [r.g, r]))
        for (const n of nodes) {
          const r = own.get(n.group)
          if (!r) continue
          const dx = r.x - (n.x ?? 0), dy = r.y - (n.y ?? 0)
          r.r = Math.max(r.r, Math.hypot(dx, dy))
          n.vx = (n.vx ?? 0) + dx * 0.2 * a
          n.vy = (n.vy ?? 0) + dy * 0.2 * a
        }
        // Regions keep clear of each other …
        for (let i = 0; i < regions.length; i++)
          for (let j = i + 1; j < regions.length; j++) {
            const p = regions[i], q = regions[j]
            const dx = q.x - p.x || 0.1, dy = q.y - p.y || 0.1
            const d = Math.hypot(dx, dy)
            const push = (Math.max(0, p.r + q.r + REGION_PAD * 2 + 10 - d) / d) * 0.35 * a
            p.vx -= dx * push
            p.vy -= dy * push
            q.vx += dx * push
            q.vy += dy * push
          }
        for (const n of nodes) {
          const r = own.get(n.group)
          if (r) {
            n.vx = (n.vx ?? 0) + r.vx
            n.vy = (n.vy ?? 0) + r.vy
            continue
          }
          // … and notes that belong to none stay outside
          for (const p of regions) {
            const dx = (n.x ?? 0) - p.x || 0.1, dy = (n.y ?? 0) - p.y || 0.1
            const d = Math.hypot(dx, dy)
            const push = (Math.max(0, p.r + REGION_PAD + 14 - d) / d) * 0.5 * a
            n.vx = (n.vx ?? 0) + dx * push
            n.vy = (n.vy ?? 0) + dy * push
          }
        }
      },
      { initialize: (ns: GNode[]) => (nodes = ns) },
    )
    g.d3Force('cluster', settings.regions ? (cluster as never) : null)
    g.d3ReheatSimulation()
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [settings.repel, settings.distance, settings.linkForce, settings.center, settings.nodeSize, settings.regions, byMastery, data])

  // another grouping is another layout: show all of it again
  useEffect(() => {
    fitted.current = false
  }, [view, inside])

  // ---- time-lapse (Obsidian's "Animate") -------------------------------------------------------

  const lapse = useRef<ReturnType<typeof setInterval>>(undefined)
  useEffect(() => () => clearInterval(lapse.current), [])
  const animate = () => {
    if (!raw) return
    clearInterval(lapse.current)
    const total = order.length
    let n = 0
    setReveal(0)
    const step = Math.max(1, Math.ceil(total / 90))
    lapse.current = setInterval(() => {
      n += step
      if (n >= total) {
        clearInterval(lapse.current)
        setReveal(null)
      } else setReveal(n)
    }, 55)
  }

  // ---- drawing ------------------------------------------------------------------------------

  // Nothing moves most of the time: then it is not drawn again 60 times a second, which would empty the battery.
  // The graph itself knows when it moves, but not that notes are still fading.
  const [fading, setFading] = useState(false)
  const settled = useRef(true)
  useEffect(() => setFading(true), [lit])

  // eased emphasis per node: 1 = highlighted/normal, 0.14 = dimmed
  const emphasis = (id: number) => {
    const target = lit === null || lit.has(id) ? 1 : 0.14
    const cur = alpha.current.get(id) ?? target
    const next = cur + (target - cur) * 0.2
    if (cur !== target) settled.current = false
    alpha.current.set(id, Math.abs(next - target) < 0.005 ? target : next)
    return next
  }

  const nodeColor = (n: GNode) => (byMastery ? (n.status === 'strong' || n.status === 'fading' || n.status === 'weak' ? pal.status[n.status] : pal.muted) : n.color)

  // Regions: one tinted, rounded area per group with its name as a caption – the notes sit on it like places on a map.
  const captions = useRef<[number, number, number, number][]>([]) // where they were drawn, so labels keep clear
  const drawRegions = (ctx: CanvasRenderingContext2D, scale: number) => {
    if (!settings.regions) return
    const groups = new Map<string, GNode[]>()
    for (const n of data.nodes) {
      if (n.x === undefined || n.y === undefined) continue
      if (!hasRegion(n.group)) continue
      const own = groups.get(n.group)
      if (own) own.push(n)
      else groups.set(n.group, [n])
    }
    const dim = lit !== null
    const pad = REGION_PAD
    captions.current = []
    const regions = [...groups.entries()]
      .filter(([, ns]) => ns.length >= 2)
      .map(([name, ns]) => {
        const pts = hull(ns.map((n) => [n.x!, n.y!]))
        const xs = pts.map((p) => p[0]), ys = pts.map((p) => p[1])
        return { name, notes: ns, color: ns[0].color, pts, minX: Math.min(...xs), maxX: Math.max(...xs), minY: Math.min(...ys), maxY: Math.max(...ys) }
      })
      // large areas first, so small ones lie on top
      .sort((a, b) => (b.maxX - b.minX) * (b.maxY - b.minY) - (a.maxX - a.minX) * (a.maxY - a.minY))

    ctx.lineJoin = 'round'
    ctx.lineCap = 'round'
    for (const r of regions) {
      // opaque tint (not alpha), so the padded outline and the fill don't add up
      const tint = mix(pal.bg, byMastery ? pal.muted : r.color, byMastery ? 0.07 : 0.085)
      ctx.beginPath()
      r.pts.forEach(([x, y], i) => (i ? ctx.lineTo(x, y) : ctx.moveTo(x, y)))
      ctx.closePath()
      ctx.fillStyle = tint
      ctx.strokeStyle = tint
      ctx.lineWidth = pad * 2
      ctx.globalAlpha = dim ? 0.55 : 1
      ctx.stroke()
      ctx.fill()
    }
    // captions on top of all areas
    ctx.textAlign = 'center'
    ctx.textBaseline = 'bottom'
    const fontSize = 10.5 / scale
    ctx.font = `600 ${fontSize}px ${FONT}`
    const spaced = ctx as CanvasRenderingContext2D & { letterSpacing?: string }
    if ('letterSpacing' in spaced) spaced.letterSpacing = `${fontSize * 0.09}px`
    for (const r of regions) {
      const name = groupLabel(r.name).split(' / ').pop()!.toUpperCase()
      const label = name.length > 26 ? name.slice(0, 25) + '…' : name
      const cx = (r.minX + r.maxX) / 2, top = r.minY - pad
      const w = ctx.measureText(label).width
      // inside the upper edge; above it when it would cover a note there
      const inside = top + fontSize * 1.5
      const covers = r.notes.some((n) => Math.abs(n.x! - cx) < w / 2 + radius(n) && n.y! + radius(n) > top && n.y! - radius(n) < inside)
      const bottom = covers ? top - fontSize * 0.3 : inside
      captions.current.push([cx - w / 2, bottom - fontSize, w, fontSize])
      ctx.globalAlpha = dim ? 0.35 : 0.9
      ctx.fillStyle = mix(pal.muted, byMastery ? pal.muted : r.color, 0.55)
      ctx.fillText(label, cx, bottom)
    }
    if ('letterSpacing' in spaced) spaced.letterSpacing = '0px'
    ctx.globalAlpha = 1
  }

  // Labels sit beside their note like place names on a map: hubs larger and darker, the rest small and quiet.
  // A label that would cover a note or another label tries the other side, then below, then is left out.
  const drawLabels = (ctx: CanvasRenderingContext2D, scale: number) => {
    ctx.textBaseline = 'middle'
    ctx.lineJoin = 'round'
    const threshold = 0.3 + settings.textFade * 2
    const zoomFade = Math.max(0, Math.min(1, (scale - threshold) / 0.5))
    // What is taken, sorted into squares, so that a label only looks at what is near.
    const cell = 60 / Math.min(1, scale)
    const squares = new Map<string, [number, number, number, number, number][]>()
    const near = function* (x: number, y: number, w: number, h: number) {
      for (let i = Math.floor(x / cell); i <= Math.floor((x + w) / cell); i++) for (let j = Math.floor(y / cell); j <= Math.floor((y + h) / cell); j++) yield `${i} ${j}`
    }
    const place = (x: number, y: number, w: number, h: number, id = 0) => {
      for (const key of near(x, y, w, h)) {
        const list = squares.get(key)
        if (list) list.push([x, y, w, h, id])
        else squares.set(key, [[x, y, w, h, id]])
      }
    }
    const { x: left, y: top } = fg.current?.screen2GraphCoords(0, 0) ?? { x: -Infinity, y: -Infinity }
    const { x: right, y: bottom } = fg.current?.screen2GraphCoords(size.w, size.h) ?? { x: Infinity, y: Infinity }
    const visible = data.nodes.filter((n) => n.x !== undefined && n.y !== undefined && n.x > left - 80 && n.x < right + 80 && n.y > top - 80 && n.y < bottom + 80)
    for (const n of visible) {
      if (n.x === undefined || n.y === undefined) continue
      const r = radius(n) + 1.5 / scale
      place(n.x - r, n.y - r, 2 * r, 2 * r, n.id)
    }
    if (settings.regions) for (const c of captions.current) place(...c)
    const hits = (x: number, y: number, w: number, h: number, own: number) => {
      for (const key of near(x, y, w, h))
        if (squares.get(key)?.some(([px, py, pw, ph, id]) => id !== own && x < px + pw && x + w > px && y < py + ph && y + h > py)) return true
      return false
    }
    const priority = (n: GNode) => (n.id === hover ? 1e6 : 0) + (n.id === focus ? 1e5 : 0) + (lit?.has(n.id) ? 1e4 : 0) + (n.bubble ? 1000 + n.bubble.notes.length : byMastery ? n.cards : n.degree)
    for (const n of visible.sort((a, b) => priority(b) - priority(a))) {
      if (n.x === undefined || n.y === undefined) continue
      const important = n.id === hover || n.id === focus || (lit?.has(n.id) ?? false)
      const hub = n.bubble ? true : byMastery ? n.cards >= 6 : n.degree >= 5
      let a = 1
      if (settings.labels === 'hover') a = important ? 1 : 0
      else if (settings.labels === 'auto') a = important ? 1 : Math.max(zoomFade && 0.65 + zoomFade * 0.35, hub ? 0.92 : n.degree >= 3 ? zoomFade * 0.5 + 0.4 : 0)
      a *= alpha.current.get(n.id) ?? 1
      if (a < 0.05) continue
      const strong = hub || n.id === hover || n.id === focus
      const fs = (strong ? 12.5 : 11.5) / scale
      ctx.font = `${strong ? 600 : 450} ${fs}px ${FONT}`
      const text = n.title.length > 30 ? n.title.slice(0, 29) + '…' : n.title
      const w = ctx.measureText(text).width
      const h = fs * 1.25
      const r = radius(n)
      const gap = (n.id === hover || n.id === focus ? 9 : 5) / scale
      const spots: [number, number, CanvasTextAlign][] = n.bubble ? [[n.x, n.y + r + gap + h / 2, 'center'], [n.x, n.y - r - gap - h / 2, 'center']] : [
        [n.x + r + gap, n.y, 'left'],
        [n.x - r - gap, n.y, 'right'],
        [n.x, n.y + r + gap + h / 2, 'center'],
        [n.x, n.y - r - gap - h / 2, 'center'],
      ]
      const spot = spots.find(([x, y, align]) => !hits(align === 'left' ? x : align === 'right' ? x - w : x - w / 2, y - h / 2, w, h, n.id)) ?? (important ? spots[0] : null)
      if (!spot) continue
      const [x, y, align] = spot
      place(align === 'left' ? x : align === 'right' ? x - w : x - w / 2, y - h / 2, w, h)
      ctx.textAlign = align
      ctx.globalAlpha = a
      ctx.lineWidth = 3.5 / scale
      ctx.strokeStyle = pal.bg
      ctx.strokeText(text, x, y)
      ctx.fillStyle = strong ? pal.text : pal.label
      ctx.fillText(text, x, y)
    }
    ctx.globalAlpha = 1
  }

  // Pointing at a note shows how similar its neighbours are.
  const drawSimilarity = (l: GLink, ctx: CanvasRenderingContext2D, scale: number) => {
    if (l.kind !== 'semantic' || !linkTouches(l, hover) || typeof l.source !== 'object' || typeof l.target !== 'object') return
    const x = (l.source.x! + l.target.x!) / 2, y = (l.source.y! + l.target.y!) / 2
    const fs = 10.5 / scale
    ctx.font = `500 ${fs}px ${FONT}`
    ctx.textAlign = 'center'
    ctx.textBaseline = 'middle'
    ctx.lineJoin = 'round'
    ctx.lineWidth = 4 / scale
    ctx.strokeStyle = pal.bg
    const text = `${Math.round(l.weight * 100)} %`
    ctx.strokeText(text, x, y)
    ctx.fillStyle = pal.label
    ctx.fillText(text, x, y)
  }

  const linkTouches = (l: GLink, id: number | null) => id !== null && (idOf(l.source) === id || idOf(l.target) === id)

  const focusTitle = focus !== undefined ? raw?.nodes.find((n) => n.id === focus)?.title : undefined
  const legend = useMemo(() => {
    const seen = new Map<string, string>()
    for (const n of raw?.nodes ?? []) {
      const c = classify(n.id, n.title, n.path)
      if (!seen.has(c.group)) seen.set(c.group, c.color)
    }
    // largest or alphabetical first, the rest (no folder / no topic) last
    const names = view === 'topics' ? topicOf.names : folders
    const rank = (g: string) => (hasRegion(g) ? names.indexOf(g) : 1e6)
    return [...seen.entries()].sort((a, b) => rank(a[0]) - rank(b[0]))
  }, [raw, classify, view, topicOf, folders])
  // The circles of an overview carry their names. Otherwise the first ones, and always those that are switched off.
  const chips = useMemo(() => {
    const off = (name: string) => settings.hiddenGroups.includes(name)
    return legend.filter(([name], i) => off(name) || (!crowded && !inside && i < 14))
  }, [legend, crowded, inside, settings.hiddenGroups])
  const statusCounts = useMemo(() => {
    const c = new Map<Status, number>()
    for (const n of data.nodes) c.set(n.status, (c.get(n.status) ?? 0) + 1)
    return c
  }, [data])

  // mean recall over all studied cards, for the time-travel headline
  const forecast = useMemo(() => {
    let sum = 0, n = 0
    for (const m of mastery.values()) {
      const studied = m.cards - m.new
      sum += m.retention * studied
      n += studied
    }
    return n ? Math.round((sum / n) * 100) : null
  }, [mastery])

  const hovered = hover !== null ? data.nodes.find((n) => n.id === hover) : undefined
  const hoveredMastery = hovered ? mastery.get(hovered.id) : undefined

  const narrow = size.w < 720
  const fitPad = narrow ? 58 : 100
  const fit = (ms: number) => {
    const g = fg.current
    if (!g) return
    g.zoomToFit(ms, fitPad)
    setTimeout(() => {
      if (g.zoom() > 1.8) g.zoom(1.8, 300)
      else if (narrow) {
        // the bars at the top are higher than the legend at the bottom: centre in what is left
        const c = g.centerAt()
        g.centerAt(c.x, c.y - 26 / g.zoom(), 200)
      }
    }, ms + 50)
  }

  return (
    <div className="graph" ref={box}>
      <div className="graph-bar">
        <label className="graph-search">
          <Icon name="search" />
          <input aria-label={t('Im Graph suchen')} placeholder={t('Im Graph suchen')} value={query} onChange={(e) => setQuery(e.target.value)} />
          {matches && <span className="graph-count">{matches.size}</span>}
        </label>
        <span className="graph-view" role="tablist" aria-label={t('Farben zeigen')}>
          <button role="tab" aria-selected={view === 'folders'} className={view === 'folders' ? 'on' : ''} onClick={() => set('view', 'folders')}>
            {t('Ordner')}
          </button>
          <button role="tab" aria-selected={view === 'topics'} className={view === 'topics' ? 'on' : ''} onClick={() => set('view', 'topics')} title={t('Gruppiert Notizen, die inhaltlich zusammengehören, egal in welchem Ordner sie liegen')}>
            {t('Themen')}
          </button>
          <button role="tab" aria-selected={byMastery} className={byMastery ? 'on' : ''} onClick={() => set('view', 'mastery')} title={t('Zeigt, wie gut du die Karten jeder Notiz gerade kannst')}>
            {t('Wissen')}
          </button>
        </span>
        {focusTitle && (
          <span className="graph-focus">
            <Icon name="target" /> {focusTitle}
            <select aria-label={t('Tiefe')} value={settings.depth} onChange={(e) => set('depth', Number(e.target.value))} title={t('Tiefe')}>
              {[1, 2, 3, 4].map((d) => <option key={d} value={d}>{d === 1 ? t('1 Schritt') : t('{n} Schritte', { n: d })}</option>)}
            </select>
            <button className="icon-btn" title={t('Ganzen Graph zeigen')} onClick={() => onFocus(undefined)}><Icon name="x" /></button>
          </span>
        )}
        {!focusTitle && inside && (
          <span className="graph-focus">
            <Icon name="folder" /> {groupLabel(inside).split('/').join(' › ')}
            <button className="icon-btn" title={t('Zurück zur Übersicht')} onClick={() => setInside('')}><Icon name="x" /></button>
          </span>
        )}
        <span className="spacer" />
        <span className="graph-actions">
          <button className="icon-btn" title={t('Zeitraffer: Notizen in der Reihenfolge ihrer Entstehung')} onClick={animate} disabled={reveal !== null || crowded || order.length > MANY}>
            <Icon name="play" />
          </button>
          <button className="icon-btn" title={t('Alles zeigen')} onClick={() => fit(500)}>
            <Icon name="fit" />
          </button>
          <button className={`icon-btn ${panel ? 'on' : ''}`} title={t('Graph-Einstellungen')} onClick={() => setPanel((p) => !p)}>
            <Icon name="sliders" />
          </button>
        </span>
      </div>

      {panel && <GraphPanel settings={settings} series={pal.series} set={set} replace={setSettings} onClose={() => setPanel(false)} />}

      {byMastery ? (
        <div className="graph-legend">
          {STATUS_ORDER.filter((s) => statusCounts.get(s)).map((s) => (
            <span key={s} className="graph-chip">
              <i className={`status-dot status-${s}`} /> {STATUS_LABEL[s]} <b>{statusCounts.get(s)}</b>
            </span>
          ))}
        </div>
      ) : (
        legend.length > 1 && chips.length > 0 && (
          <div className="graph-legend">
            {chips.map(([name, color]) => {
              const off = settings.hiddenGroups.includes(name)
              return (
                <button
                  key={name}
                  className={`graph-chip ${off ? 'off' : ''}`}
                  title={off ? t('Einblenden') : t('Ausblenden')}
                  onClick={() => set('hiddenGroups', off ? settings.hiddenGroups.filter((x) => x !== name) : [...settings.hiddenGroups, name])}
                >
                  <i style={{ background: color }} /> {groupLabel(name)}
                </button>
              )
            })}
          </div>
        )
      )}

      <ForceGraph2D<GNode, GLink>
        ref={fg}
        graphData={data}
        width={size.w}
        height={size.h}
        backgroundColor={pal.bg}
        autoPauseRedraw={!fading}
        nodeId="id"
        nodeLabel={() => ''}
        cooldownTicks={reveal !== null ? 30 : 160}
        d3VelocityDecay={0.34}
        onEngineStop={() => {
          if (fitted.current) return
          fitted.current = true
          fit(400)
        }}
        onRenderFramePre={(ctx, scale) => {
          settled.current = true
          drawRegions(ctx, scale)
        }}
        nodeCanvasObject={(n, ctx, scale) => {
          const e = emphasis(n.id)
          const isHover = n.id === hover
          const marked = isHover || n.id === focus || (matches?.has(n.id) && hover === null)
          const r = radius(n) * (isHover ? 1.15 : 1)
          if (n.bubble) {
            const color = nodeColor(n)
            ctx.globalAlpha = e
            ctx.beginPath()
            ctx.arc(n.x!, n.y!, r, 0, Math.PI * 2)
            ctx.fillStyle = mix(pal.bg, color, isHover ? 0.32 : 0.2)
            ctx.fill()
            ctx.lineWidth = (marked ? 2.5 : 1.5) / scale
            ctx.strokeStyle = color
            ctx.stroke()
            const count = n.bubble.notes.length.toLocaleString(locale)
            const fs = Math.min(13 / scale, (r * 1.7) / Math.max(2, count.length * 0.62))
            if (fs * scale >= 7) {
              ctx.font = `600 ${fs}px ${FONT}`
              ctx.textAlign = 'center'
              ctx.textBaseline = 'middle'
              ctx.fillStyle = pal.text
              ctx.fillText(count, n.x!, n.y!)
            }
            ctx.globalAlpha = 1
            return
          }
          const hollow = byMastery && (n.status === 'new' || n.status === 'none')
          ctx.globalAlpha = e
          ctx.beginPath()
          ctx.arc(n.x!, n.y!, r, 0, Math.PI * 2)
          if (hollow) {
            // not studied yet / no cards: an outline only, so filled dots are what you have actually learned
            ctx.fillStyle = pal.bg
            ctx.fill()
            ctx.lineWidth = (n.status === 'new' ? 1.6 : 1.1) / Math.max(scale, 0.7)
            ctx.strokeStyle = n.status === 'new' ? pal.accent : withAlpha(pal.muted, 0.8)
            ctx.stroke()
          } else {
            ctx.fillStyle = nodeColor(n)
            ctx.fill()
            // a hairline of paper around each dot keeps touching notes and crossing links apart
            ctx.lineWidth = 1.5 / scale
            ctx.strokeStyle = pal.bg
            ctx.stroke()
          }
          if (marked) {
            ctx.lineWidth = 1.5 / scale
            ctx.strokeStyle = pal.text
            ctx.beginPath()
            ctx.arc(n.x!, n.y!, r + 3 / scale, 0, Math.PI * 2)
            ctx.stroke()
          }
          ctx.globalAlpha = 1
        }}
        nodePointerAreaPaint={(n, color, ctx) => {
          ctx.fillStyle = color
          ctx.beginPath()
          ctx.arc(n.x!, n.y!, radius(n) + 6, 0, Math.PI * 2)
          ctx.fill()
        }}
        onRenderFramePost={(ctx, scale) => {
          drawLabels(ctx, scale)
          if (fading && settled.current) setFading(false)
        }}
        linkColor={(l) => {
          const a = Math.min(alpha.current.get(idOf(l.source)) ?? 1, alpha.current.get(idOf(l.target)) ?? 1)
          if (hover !== null && linkTouches(l, hover)) return withAlpha(pal.text, 0.7)
          if (a < 0.5) return pal.faint
          // inside a group the lines take its colour, so what belongs together reads as one
          const s = l.source as GNode, e = l.target as GNode
          const tinted = !byMastery && !!s.group && s.group === e.group && hasRegion(s.group)
          if (l.kind !== 'semantic') return tinted ? withAlpha(s.color, 0.5) : pal.link
          const strength = Math.min(1, Math.max(0, (l.weight - 0.5) / 0.25))
          return tinted ? withAlpha(s.color, 0.2 + strength * 0.25) : withAlpha(pal.label, 0.16 + strength * 0.2)
        }}
        linkWidth={(l) => (l.count ? 0.6 + Math.log2(l.count) * 0.35 : 1) * settings.linkWidth * (hover !== null && linkTouches(l, hover) ? 1.4 : l.kind === 'semantic' ? 0.6 + 2.4 * Math.max(0, l.weight - 0.5) : 1.1)}
        linkCanvasObjectMode={() => 'after'}
        linkCanvasObject={drawSimilarity}
        linkDirectionalArrowLength={(l) => (settings.arrows && l.kind === 'link' ? 3.5 * settings.linkWidth : 0)}
        linkDirectionalArrowRelPos={1}
        linkDirectionalArrowColor={() => pal.label}
        onNodeHover={(n) => {
          setHover(n ? n.id : null)
          setTip(n && fg.current ? fg.current.graph2ScreenCoords(n.x!, n.y!) : null)
        }}
        onNodeClick={(n, e) => (n.bubble ? (setHover(null), setTip(null), setInside(n.bubble.key)) : e.shiftKey || e.altKey ? onFocus(n.id) : onOpen(n.id))}
        onNodeRightClick={(n) => (n.bubble ? setInside(n.bubble.key) : onFocus(n.id))}
        onNodeDragEnd={(n) => {
          // pin dragged notes where they were dropped, like Obsidian
          ;(n as GNode & { fx?: number; fy?: number }).fx = n.x
          ;(n as GNode & { fx?: number; fy?: number }).fy = n.y
        }}
        onZoom={() => setTip(null)}
        onBackgroundClick={() => setQuery('')}
      />

      {hovered && tip && (
        <div className="graph-tip" style={{ left: Math.min(Math.max(tip.x - 20, 12), size.w - 250), top: tip.y + 26 > size.h - 96 ? tip.y - 96 : tip.y + 26 }}>
          <b>{hovered.title}</b>
          {hovered.bubble && <span className="graph-tip-row">{t('{n} Notizen', { n: hovered.bubble.notes.length.toLocaleString(locale) })}{hovered.cards > 0 && ` · ${t('{n} Karten', { n: hovered.cards.toLocaleString(locale) })}`}</span>}
          {!hovered.bubble && <span className="graph-tip-path">{hovered.path.split('/').slice(0, -1).join(' › ') || t('Notizen')}</span>}
          {hovered.bubble ? null : hoveredMastery ? (
            <span className="graph-tip-row">
              <i className={`status-dot status-${hovered.status}`} />
              {STATUS_LABEL[hovered.status]}
              {hovered.status !== 'new' && ` · ${t('{n} % abrufbar', { n: Math.round(hoveredMastery.retention * 100) })}`}
              {' · '}
              {hoveredMastery.cards === 1 ? t('1 Karte') : t('{n} Karten', { n: hoveredMastery.cards })}
              {hoveredMastery.due > 0 && ` · ${t('{n} fällig', { n: hoveredMastery.due })}`}
            </span>
          ) : (
            <span className="graph-tip-row muted">{t('Keine Karten')}</span>
          )}
        </div>
      )}

      {byMastery && (
        <div className="graph-time">
          <div className="graph-time-head">
            <b>{ahead === 0 ? t('Heute') : ahead === 1 ? t('Morgen') : t('In {n} Tagen', { n: ahead })}</b>
            {ahead > 0 && <span>{dayFmt.format(Date.now() + ahead * DAY)}</span>}
            <span className="graph-time-avg">{forecast !== null ? t('Ø {n} % abrufbar', { n: forecast }) : ''}</span>
          </div>
          <input
            type="range"
            min={0}
            max={horizon}
            value={Math.min(ahead, horizon)}
            aria-label={t('Zeitreise: Wissensstand an einem späteren Tag')}
            style={{ '--fill': `${(Math.min(ahead, horizon) / horizon) * 100}%` } as React.CSSProperties}
            onChange={(e) => setAhead(Number(e.target.value))}
          />
          <div className="graph-time-row">
            {ahead > 0 && <button onClick={() => setAhead(0)}>{t('Heute')}</button>}
            {upcoming.slice(0, 3).map((e) => (
              <button key={e.name} className={ahead === e.days ? 'on' : ''} onClick={() => setAhead(e.days)} title={t('Zum Prüfungstag springen')}>
                {e.name}
              </button>
            ))}
            {ahead > 0 && (
              <span className="graph-time-study" role="group" aria-label={t('Annahme bis dahin')}>
                {[0, 15, 30].map((m) => (
                  <button key={m} className={studyMin === m ? 'on' : ''} onClick={() => setStudyMin(m)}>
                    {m === 0 ? t('ohne Lernen') : t('{n} Min/Tag', { n: m })}
                  </button>
                ))}
              </span>
            )}
          </div>
          {ahead > 0 && studyMin > 0 && <p className="graph-time-note">{t('Annahme: Du lernst jeden Tag und weißt jede Karte.')}</p>}
        </div>
      )}

      {reveal !== null && <div className="graph-timelapse">{t('{n} / {total} Notizen', { n: reveal, total: order.length })}</div>}
      {byMastery && (statusCounts.get('weak') || statusCounts.get('fading')) ? (
        <button
          className="graph-study"
          onClick={() => {
            // the weakest note first: lowest recall among the notes that are slipping
            const worst = data.nodes
              .filter((n) => n.status === 'weak' || n.status === 'fading')
              .sort((a, b) => (mastery.get(a.id)?.retention ?? 1) - (mastery.get(b.id)?.retention ?? 1))[0]
            if (worst) onStudy(worst.path, worst.title)
          }}
        >
          <Icon name="cards" /> {t('Schwächste Notiz lernen')}
        </button>
      ) : (
        <div className="graph-hint">
          {overviewOpen && data.left
            ? view === 'topics' ? t('Zu sehen sind die größten Themen, {left} weitere Notizen nicht. Ein Klick zeigt die Notizen darin.', { left: data.left.toLocaleString(locale) }) : t('Zu sehen sind die größten Ordner, {left} weitere Notizen nicht. Ein Klick zeigt die Notizen darin.', { left: data.left.toLocaleString(locale) })
            : overviewOpen
            ? view === 'topics' ? t('Jeder Kreis ist ein Thema. Ein Klick zeigt die Notizen darin.') : t('Jeder Kreis ist ein Ordner. Ein Klick zeigt die Notizen darin.')
            : data.left ? t('Zu sehen sind die {n} Notizen mit den meisten Verbindungen, {left} weitere nicht.', { n: data.nodes.length.toLocaleString(locale), left: data.left.toLocaleString(locale) })
            : t('Klick öffnet · Rechtsklick zeigt die Umgebung · Ziehen pinnt')}
        </div>
      )}
    </div>
  )
}
