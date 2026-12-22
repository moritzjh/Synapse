import MoreMenu from '../components/MoreMenu'
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react'
import type { NoteSummary, Tree } from '../api'
import Crumbs from '../components/Crumbs'
import { Icon, type IconName } from '../components/Icons'
import { baseOf, parentOf } from '../components/tree'
import { t } from '../i18n'
import { openPdf } from '../ask/PdfViewer'
import { safeHref } from '../publish/render'
import { canvasApi, vaultFile } from './api'
import CardView, { EditField } from './CardView'
import {
  addItems, arrowsOf, boundsOf, cardsOf, COLORS, colorOf, copyItems, curveBetween, curveOf, GRID, holds, nearestSide, newId, nextCard, patchEdge, patchNodes, removeItems, sidePoint, snapMove,
  touches, withContents, type Arrow, type Board, type CardNode, type Point, type Rect, type Side, type Snap,
} from './model'
import { canvasTitle, cardName, isCanvas, isImage, isPdf } from './names'
import PickNote from './PickNote'
import { useBoard } from './useBoard'

interface Props {
  path: string
  tree: Tree
  phone: boolean
  onBack: () => void
  onOpenNote: (id: number) => void
  onOpenCanvas: (path: string) => void
  onOpenFolder: (path: string) => void
  onDelete: (path: string) => void
  /** renamed, or saved again under another name */
  onMoved: (path: string) => void
  onChanged: () => void
}

interface Eye {
  x: number
  y: number
  z: number
}
const MIN_ZOOM = 0.08, MAX_ZOOM = 3
const TEXT_ZOOM = 0.28 // smaller than this nobody can read a card
const DRAG_AFTER = 4 // px a finger or mouse may tremble
const eyes = new Map<string, Eye>() // where each canvas was left, while the app is open

/** An arrow that is being drawn. */
interface Line {
  from: CardNode
  side: Side
  to: Point
  over: string | null
}

type Gesture =
  | { kind: 'pan'; at: Point; eye: Eye; tap: boolean }
  | { kind: 'press'; at: Point; id: string | null; shift: boolean; touch: boolean; open: boolean }
  | { kind: 'move'; at: Point; ids: Set<string>; box: Rect; others: Rect[]; start: Board }
  | { kind: 'size'; at: Point; card: CardNode; corner: string; start: Board }
  | { kind: 'select'; at: Point; before: Set<string> }
  | { kind: 'arrow'; from: CardNode; side: Side }
  | { kind: 'pinch'; distance: number; middle: Point; eye: Eye }

/** Cards copied here can be pasted on another canvas too. */
let clipboard: { nodes: CardNode[]; edges: Arrow[]; text: string } | null = null

const HEAD = 11 // length of an arrow head
const head = (p: Point, angle: number) => {
  const at = (a: number) => `${p.x - HEAD * Math.cos(angle + a)},${p.y - HEAD * Math.sin(angle + a)}`
  return `${p.x},${p.y} ${at(0.42)} ${at(-0.42)}`
}
const none = new Set<string>()

export default function CanvasPage(props: Props) {
  const { path, tree, phone, onOpenNote, onOpenCanvas } = props
  const file = (tree.canvases ?? []).find((c) => c.path === path)
  const { board, state, problem, notice, dismiss, commit, undo, redo, steps, flush, saveAsNew, current } = useBoard(path, file?.updated_at, props.onChanged)

  const stage = useRef<HTMLDivElement>(null)
  const [size, setSize] = useState({ width: 0, height: 0 })
  const [eye, setEye] = useState<Eye>(() => eyes.get(path) ?? { x: 0, y: 0, z: 1 })
  const [selected, setSelected] = useState<Set<string>>(none)
  const [editing, setEditing] = useState<string | null>(null)
  const [draft, setDraftState] = useState<Board | null>(null) // while something is dragged
  const [lines, setLines] = useState<Snap['lines']>([])
  const [frame, setFrame] = useState<Rect | null>(null)
  const [line, setLineState] = useState<Line | null>(null)
  const [picking, setPicking] = useState(false)
  const [message, setMessage] = useState<string | null>(null)
  const [title, setTitle] = useState(canvasTitle(path))
  const gesture = useRef<Gesture | null>(null)
  // The pointer may be let go before the last move was drawn: these are always the latest.
  const drafted = useRef<Board | null>(null)
  const lined = useRef<Line | null>(null)
  const setDraft = (b: Board | null) => setDraftState((drafted.current = b))
  const setLine = (l: Line | null) => setLineState((lined.current = l))
  const pointers = useRef(new Map<number, Point>())
  const lastTap = useRef({ at: 0, id: '' as string | null })
  const space = useRef(false)
  const mouse = useRef<Point | null>(null) // on the canvas, for pasting there

  const shown = draft ?? board
  const ready = board !== null && !problem // the stage is there
  const cards = useMemo(() => (shown ? cardsOf(shown) : []), [shown])
  const byId = useMemo(() => new Map(cards.map((c) => [c.id, c])), [cards])
  const arrows = useMemo(() => (shown ? arrowsOf(shown, byId) : []), [shown, byId])
  const notes = useMemo(() => new Map(tree.notes.map((n) => [n.path, n])), [tree.notes])
  const noteOf = useCallback((c: CardNode): NoteSummary | undefined => (c.type === 'file' ? notes.get(String(c.file)) : undefined), [notes])

  // Everything an event handler needs, as it is right now.
  const live = useRef({ cards, byId, arrows, eye, size, selected, editing })
  live.current = { cards, byId, arrows, eye, size, selected, editing }

  const moveEye = useCallback((next: Eye) => {
    eyes.set(path, next)
    live.current.eye = next
    setEye(next)
  }, [path])

  const toWorld = useCallback((clientX: number, clientY: number): Point => {
    const r = stage.current!.getBoundingClientRect()
    const e = live.current.eye
    return { x: (clientX - r.left - e.x) / e.z, y: (clientY - r.top - e.y) / e.z }
  }, [])
  const middle = () => ({ x: (live.current.size.width / 2 - live.current.eye.x) / live.current.eye.z, y: (live.current.size.height / 2 - live.current.eye.y) / live.current.eye.z })

  const zoomTo = useCallback((z: number, at?: Point) => {
    const { eye: e, size: s } = live.current
    const p = at ?? { x: s.width / 2, y: s.height / 2 }
    const next = Math.min(MAX_ZOOM, Math.max(MIN_ZOOM, z))
    moveEye({ z: next, x: p.x - ((p.x - e.x) / e.z) * next, y: p.y - ((p.y - e.y) / e.z) * next })
  }, [moveEye])

  const fit = useCallback((what?: Rect[]) => {
    const { size: s, cards: all } = live.current
    const b = boundsOf(what?.length ? what : all)
    if (!s.width) return
    if (!b) return moveEye({ x: s.width / 2, y: s.height / 2, z: 1 })
    const z = Math.min(1, Math.max(MIN_ZOOM, Math.min((s.width - 60) / b.width, (s.height - 150) / b.height)))
    moveEye({ z, x: s.width / 2 - (b.x + b.width / 2) * z, y: (s.height - 40) / 2 - (b.y + b.height / 2) * z })
  }, [moveEye])

  useLayoutEffect(() => {
    const el = stage.current
    if (!el) return
    const measure = () => setSize({ width: el.clientWidth, height: el.clientHeight })
    measure()
    const watch = new ResizeObserver(measure)
    watch.observe(el)
    return () => watch.disconnect()
  }, [ready])

  // First look at a canvas: all of it.
  const placed = useRef(eyes.has(path))
  useEffect(() => {
    if (!board || !size.width || placed.current) return
    placed.current = true
    fit()
    stage.current?.focus({ preventScroll: true })
  }, [board, size, fit])

  useEffect(() => {
    if (!message) return
    const timer = setTimeout(() => setMessage(null), 5000)
    return () => clearTimeout(timer)
  }, [message])

  // Writing needs a size at which one can read.
  useEffect(() => {
    const card = editing ? live.current.byId.get(editing) : undefined
    const { eye: e, size: s } = live.current
    if (!card || e.z >= 0.6) return
    const at = { x: card.x + card.width / 2, y: card.type === 'group' ? card.y : card.y + card.height / 2 }
    moveEye({ z: 0.9, x: s.width / 2 - at.x * 0.9, y: s.height * 0.35 - at.y * 0.9 })
  }, [editing, moveEye])

  // ---- changes ------------------------------------------------------------------------

  const add = (nodes: CardNode[], edges: Arrow[] = [], edit = false) => {
    commit((b) => addItems(b, nodes, edges))
    setSelected(new Set(nodes.map((n) => n.id)))
    setEditing(edit ? nodes[0].id : null)
    if (!edit) stage.current?.focus({ preventScroll: true })
  }
  const snapped = (v: number) => Math.round(v / GRID) * GRID
  const around = (at: Point, width: number, height: number): Rect => ({ x: snapped(at.x - width / 2), y: snapped(at.y - height / 2), width, height })

  /** A free place near the middle of the screen, so that new cards do not lie on others. */
  const freePlace = (width: number, height: number): Point => {
    const m = middle()
    for (let ring = 0; ring < 12; ring++)
      for (const [dx, dy] of ring ? [[1, 0], [0, 1], [-1, 0], [0, -1], [1, 1], [-1, 1], [1, -1], [-1, -1]] : [[0, 0]]) {
        const p = { x: m.x + dx * ring * 80, y: m.y + dy * ring * 80 }
        if (!live.current.cards.some((c) => c.type !== 'group' && touches(c, around(p, width + 20, height + 20)))) return p
      }
    return m
  }
  const addText = (at?: Point, text = '') => add([{ id: newId(), type: 'text', text, ...around(at ?? freePlace(260, 120), 260, 120) }], [], !text)
  const addLink = (at?: Point, url = '') => add([{ id: newId(), type: 'link', url, ...around(at ?? freePlace(300, 80), 300, 80) }], [], !url)
  const addNotes = (list: NoteSummary[], at?: Point) => {
    const p = at ?? freePlace(380, 380)
    add(list.map((n, i) => ({ id: newId(), type: 'file', file: n.path, ...around({ x: p.x + i * 400, y: p.y }, 380, 380) })))
  }
  const addCanvas = (file: string, at?: Point) => add([{ id: newId(), type: 'file', file, ...around(at ?? freePlace(260, 60), 260, 60) }])

  const addFiles = async (files: File[], at?: Point) => {
    const p = at ?? freePlace(400, 300)
    const made: CardNode[] = []
    for (const f of files) {
      if (!f.type.startsWith('image/') && f.type !== 'application/pdf') {
        setMessage(t('Hier gehen nur Bilder und PDFs.'))
        continue
      }
      try {
        const form = new FormData()
        form.append('file', f)
        const res = await fetch('/api/uploads', { method: 'POST', body: form })
        if (!res.ok) throw new Error()
        const file = ((await res.json()).url as string).replace(/^\/uploads\//, 'attachments/')
        let width = 400, height = 520
        if (f.type.startsWith('image/')) {
          const img = await createImageBitmap(f).catch(() => null) // no size: an SVG
          height = img ? Math.max(40, Math.round((width * img.height) / img.width)) : 300
          if (height > 700) [width, height] = [Math.round((width * 700) / height), 700]
          img?.close()
        }
        made.push({ id: newId(), type: 'file', file: decodeURIComponent(file), ...around({ x: p.x + made.length * 420, y: p.y }, width, height) })
      } catch {
        setMessage(t('„{name}“ konnte nicht hinzugefügt werden.', { name: f.name }))
      }
    }
    if (made.length) add(made)
  }
  const pickFiles = () => {
    const input = document.createElement('input')
    input.type = 'file'
    input.accept = 'image/*,application/pdf'
    input.multiple = true
    input.onchange = () => void addFiles([...(input.files ?? [])])
    input.click()
  }
  const addGroup = () => {
    const inIt = boundsOf([...selected].map((id) => byId.get(id)).filter((c): c is CardNode => !!c))
    const place: Rect = inIt ? { x: snapped(inIt.x - 40), y: snapped(inIt.y - 40), width: snapped(inIt.width + 80), height: snapped(inIt.height + 80) } : around(middle(), 480, 340)
    add([{ id: newId(), type: 'group', label: '', ...place }], [], true)
  }
  const remove = () => {
    if (!selected.size) return
    commit((b) => removeItems(b, selected))
    setSelected(none)
  }
  const paint = (color: string | undefined) => {
    commit((b) => {
      let next = patchNodes(b, new Map([...selected].map((id) => [id, { color }])))
      for (const id of selected) if (!byId.has(id)) next = patchEdge(next, id, { color })
      return next
    })
  }
  const connect = (from: string, to: string, fromSide?: Side, toSide?: Side) => {
    const a = byId.get(from)!, b = byId.get(to)!
    const middleOf = (r: Rect) => ({ x: r.x + r.width / 2, y: r.y + r.height / 2 })
    const e: Arrow = { id: newId(), fromNode: from, fromSide: fromSide ?? nearestSide(a, middleOf(b)), toNode: to, toSide: toSide ?? nearestSide(b, middleOf(a)) }
    commit((x) => addItems(x, [], [e]))
    setSelected(new Set([e.id]))
  }
  const picked = () => {
    const ids = withContents(cards, selected)
    return { nodes: cards.filter((c) => ids.has(c.id)), edges: arrows.filter((e) => ids.has(e.fromNode) && ids.has(e.toNode)) }
  }
  const duplicate = () => {
    const { nodes, edges } = picked()
    if (!nodes.length) return
    const c = copyItems(nodes, edges, GRID * 2, GRID * 2)
    add(c.nodes, c.edges)
  }

  const edited = useCallback((id: string, value: string) => {
    setEditing((e) => (e === id ? null : e))
    const node = cardsOf(current.current).find((n) => n.id === id)
    if (!node) return commit((b) => (arrowsOf(b, new Map(cardsOf(b).map((c) => [c.id, c]))).some((e) => e.id === id && (e.label ?? '') !== value.trim()) ? patchEdge(b, id, { label: value.trim() || undefined }) : b))
    const key = node.type === 'group' ? 'label' : node.type === 'link' ? 'url' : 'text'
    let next = key === 'text' ? value : value.trim()
    if (key === 'url' && next && !/^[a-z][a-z0-9+.-]*:/i.test(next)) next = `https://${next}`
    if ((node[key] ?? '') !== next) commit((b) => patchNodes(b, new Map([[id, { [key]: next }]])))
  }, [commit, current])

  const open = (id: string) => {
    const card = live.current.byId.get(id)
    if (!card) return
    const note = noteOf(card)
    const name = String(card.file ?? '')
    if (note) void flush().then(() => onOpenNote(note.id))
    else if (card.type === 'link') {
      const href = safeHref(card.url)
      if (href) window.open(href, '_blank', 'noopener,noreferrer')
      else setEditing(id)
    } else if (card.type !== 'file') setEditing(id)
    else if (isPdf(name)) openPdf({ url: vaultFile(name), title: baseOf(name), page: 1 })
    else if (isCanvas(name) && tree.canvases?.some((c) => c.path === name)) void flush().then(() => onOpenCanvas(name))
    else if (isImage(name)) fit([card])
  }

  // ---- mouse, pen and fingers ---------------------------------------------------------

  const cardAt = (p: Point): CardNode | null => {
    const all = live.current.cards
    for (const group of [false, true]) for (let i = all.length - 1; i >= 0; i--) if ((all[i].type === 'group') === group && holds(all[i], p.x, p.y)) return all[i]
    return null
  }
  const reset = () => {
    gesture.current = null
    setDraft(null)
    setLines([])
    setFrame(null)
    setLine(null)
  }

  const onPointerDown = (e: React.PointerEvent) => {
    const target = e.target as HTMLElement
    if (target.closest('.cv-edit')) return
    const at = { x: e.clientX, y: e.clientY }
    const el = stage.current!
    const touch = e.pointerType === 'touch'
    el.focus({ preventScroll: true }) // ends typing in a card
    pointers.current.set(e.pointerId, at)
    el.setPointerCapture(e.pointerId)
    if (pointers.current.size === 2) {
      reset()
      const [a, b] = [...pointers.current.values()]
      gesture.current = { kind: 'pinch', distance: Math.hypot(a.x - b.x, a.y - b.y) || 1, middle: { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 }, eye: live.current.eye }
      return
    }
    if (pointers.current.size > 2 || (e.button !== 0 && e.button !== 1)) return
    if (e.button === 1 || space.current) {
      e.preventDefault()
      gesture.current = { kind: 'pan', at, eye: live.current.eye, tap: false }
      return
    }
    const id = target.closest<HTMLElement>('[data-card]')?.dataset.card ?? target.closest<HTMLElement>('[data-arrow]')?.dataset.arrow ?? null
    const card = id ? live.current.byId.get(id) : undefined
    const dot = target.dataset.dot as Side | undefined
    if (card && dot) gesture.current = { kind: 'arrow', from: card, side: dot }
    else if (card && target.dataset.size) gesture.current = { kind: 'size', at, card, corner: target.dataset.size, start: current.current }
    else gesture.current = { kind: 'press', at, id, shift: e.shiftKey || e.ctrlKey || e.metaKey, touch, open: !!target.closest('[data-open]') }
  }

  const startDrag = (g: Extract<Gesture, { kind: 'press' }>) => {
    const { cards: all, byId: map, selected: sel, eye: e } = live.current
    const card = g.id ? map.get(g.id) : undefined
    // a finger moves the canvas, and only cards that were chosen before
    if (!card || (g.touch && !sel.has(card.id))) {
      gesture.current = g.touch || !!g.id ? { kind: 'pan', at: g.at, eye: e, tap: false } : { kind: 'select', at: g.at, before: g.shift ? sel : none }
      return
    }
    const chosen = sel.has(card.id) ? sel : new Set([card.id])
    if (chosen !== sel) setSelected(chosen)
    const ids = withContents(all, chosen)
    const view = visible(live.current.eye, live.current.size, 0)
    gesture.current = {
      kind: 'move', at: g.at, ids, start: current.current,
      box: boundsOf(all.filter((c) => ids.has(c.id)))!,
      others: all.filter((c) => !ids.has(c.id) && touches(c, view)),
    }
  }

  const onPointerMove = (e: React.PointerEvent) => {
    const at = { x: e.clientX, y: e.clientY }
    mouse.current = toWorld(e.clientX, e.clientY)
    if (!pointers.current.has(e.pointerId)) return
    pointers.current.set(e.pointerId, at)
    if (gesture.current?.kind === 'press') {
      if (Math.hypot(at.x - gesture.current.at.x, at.y - gesture.current.at.y) < DRAG_AFTER * (gesture.current.touch ? 2 : 1)) return
      startDrag(gesture.current)
    }
    const g = gesture.current
    if (!g) return
    const z = live.current.eye.z
    if (g.kind === 'pinch') {
      const [a, b] = [...pointers.current.values()]
      const r = stage.current!.getBoundingClientRect()
      const next = Math.min(MAX_ZOOM, Math.max(MIN_ZOOM, (g.eye.z * Math.hypot(a.x - b.x, a.y - b.y)) / g.distance))
      const now = { x: (a.x + b.x) / 2 - r.left, y: (a.y + b.y) / 2 - r.top }
      moveEye({ z: next, x: now.x - ((g.middle.x - r.left - g.eye.x) / g.eye.z) * next, y: now.y - ((g.middle.y - r.top - g.eye.y) / g.eye.z) * next })
    } else if (g.kind === 'pan') moveEye({ ...g.eye, x: g.eye.x + at.x - g.at.x, y: g.eye.y + at.y - g.at.y })
    else if (g.kind === 'move') {
      const dx = (at.x - g.at.x) / z, dy = (at.y - g.at.y) / z
      const box = { ...g.box, x: g.box.x + dx, y: g.box.y + dy }
      const snap: Snap = e.altKey ? { dx: 0, dy: 0, lines: [] } : snapMove(box, g.others, 7 / z)
      const x = Math.round(dx + snap.dx), y = Math.round(dy + snap.dy)
      setLines(snap.lines)
      setDraft(patchNodes(g.start, new Map(live.current.cards.length ? cardsOf(g.start).filter((c) => g.ids.has(c.id)).map((c) => [c.id, { x: c.x + x, y: c.y + y }]) : [])))
    } else if (g.kind === 'size') {
      const c = g.card
      const grid = e.altKey ? 1 : GRID
      const step = (v: number) => Math.round(v / grid) * grid
      const dx = (at.x - g.at.x) / z, dy = (at.y - g.at.y) / z
      const min = c.type === 'text' || c.type === 'link' ? 40 : 60
      let left = c.x, top = c.y, right = c.x + c.width, bottom = c.y + c.height
      if (g.corner.includes('w')) left = Math.min(step(left + dx), right - min)
      if (g.corner.includes('e')) right = Math.max(step(right + dx), left + min)
      if (g.corner.includes('n')) top = Math.min(step(top + dy), bottom - min)
      if (g.corner.includes('s')) bottom = Math.max(step(bottom + dy), top + min)
      // pictures keep their shape
      if (c.type === 'file' && isImage(String(c.file)) && !e.shiftKey) {
        const height = Math.round(((right - left) * c.height) / c.width)
        if (g.corner.includes('n')) top = bottom - height
        else bottom = top + height
      }
      setDraft(patchNodes(g.start, new Map([[c.id, { x: left, y: top, width: right - left, height: bottom - top }]])))
    } else if (g.kind === 'select') {
      const a = toWorld(g.at.x, g.at.y), b = toWorld(at.x, at.y)
      const box = { x: Math.min(a.x, b.x), y: Math.min(a.y, b.y), width: Math.abs(a.x - b.x), height: Math.abs(a.y - b.y) }
      setFrame(box)
      setSelected(new Set([...g.before, ...live.current.cards.filter((c) => (c.type === 'group' ? holds(box, c.x, c.y) && holds(box, c.x + c.width, c.y + c.height) : touches(c, box))).map((c) => c.id)]))
    } else if (g.kind === 'arrow') {
      const p = toWorld(at.x, at.y)
      const over = cardAt(p)
      setLine({ from: g.from, side: g.side, to: p, over: over && over.id !== g.from.id && over.type !== 'group' ? over.id : null })
    }
  }

  const onPointerUp = (e: React.PointerEvent) => {
    if (!pointers.current.delete(e.pointerId)) return
    const g = gesture.current
    if (g?.kind === 'pinch') {
      // the finger that stays goes on moving the canvas
      const rest = [...pointers.current.values()][0]
      gesture.current = rest ? { kind: 'pan', at: rest, eye: live.current.eye, tap: false } : null
      return
    }
    const p = toWorld(e.clientX, e.clientY)
    if ((g?.kind === 'move' || g?.kind === 'size') && drafted.current) commit(drafted.current)
    if (g?.kind === 'arrow' && lined.current) {
      const over = lined.current.over
      if (over) connect(g.from.id, over, g.side, nearestSide(byId.get(over)!, p))
      else {
        // into the open: a new card at the end of the arrow
        const card: CardNode = { id: newId(), type: 'text', text: '', ...around(p, 260, 120) }
        add([card], [{ id: newId(), fromNode: g.from.id, fromSide: g.side, toNode: card.id, toSide: nearestSide(card, sidePoint(g.from, g.side)) }], true)
      }
    }
    if (g?.kind === 'press') tap(g, p)
    reset()
  }

  const tap = (g: Extract<Gesture, { kind: 'press' }>, p: Point) => {
    const twice = Date.now() - lastTap.current.at < 350 && lastTap.current.id === g.id
    lastTap.current = { at: twice ? 0 : Date.now(), id: g.id }
    if (g.shift && g.id) {
      const next = new Set(selected)
      if (!next.delete(g.id)) next.add(g.id)
      return setSelected(next)
    }
    if (g.open && g.id) return open(g.id)
    if (twice) {
      if (!g.id) return addText(p)
      const card = byId.get(g.id)
      if (card?.type === 'group' && !(p.y < card.y + 30)) return addText(p) // a double click into a group writes into it
      return card ? open(g.id) : setEditing(g.id)
    }
    setSelected(g.id ? new Set([g.id]) : none)
  }

  // Not through React: it would not let us stop the browser's own zoom.
  useEffect(() => {
    const el = stage.current
    if (!el) return
    const onWheel = (e: WheelEvent) => {
      if ((e.target as Element).closest('.cv-edit')) return
      const r = el.getBoundingClientRect()
      const unit = e.deltaMode === 1 ? 32 : 1
      const { eye: now } = live.current
      if (e.ctrlKey || e.metaKey) {
        e.preventDefault()
        return zoomTo(now.z * Math.exp((-e.deltaY * unit) / (Math.abs(e.deltaY) > 40 ? 400 : 100)), { x: e.clientX - r.left, y: e.clientY - r.top })
      }
      // a selected card with more in it than fits scrolls first
      const body = (e.target as Element).closest('.cv-body.scrolls')
      if (body && !e.shiftKey && (e.deltaY > 0 ? body.scrollTop + body.clientHeight < body.scrollHeight - 1 : body.scrollTop > 0)) return
      e.preventDefault()
      const [dx, dy] = e.shiftKey && !e.deltaX ? [e.deltaY, 0] : [e.deltaX, e.deltaY]
      moveEye({ ...now, x: now.x - dx * unit, y: now.y - dy * unit })
    }
    el.addEventListener('wheel', onWheel, { passive: false })
    return () => el.removeEventListener('wheel', onWheel)
  }, [ready, moveEye, zoomTo])

  // ---- keyboard -----------------------------------------------------------------------

  const reveal = (c: Rect) => {
    const v = visible(live.current.eye, live.current.size, -20)
    if (holds(v, c.x, c.y) && holds(v, c.x + c.width, c.y + c.height)) return
    const { z } = live.current.eye
    moveEye({ z, x: size.width / 2 - (c.x + c.width / 2) * z, y: size.height / 2 - (c.y + c.height / 2) * z })
  }

  const onKeyDown = (e: React.KeyboardEvent) => {
    if (e.target !== stage.current || e.nativeEvent.isComposing) return
    const mod = e.ctrlKey || e.metaKey
    const key = e.key.toLowerCase()
    const arrow = { arrowleft: [-1, 0], arrowright: [1, 0], arrowup: [0, -1], arrowdown: [0, 1] }[key]
    const only = selected.size === 1 ? [...selected][0] : null
    const zoomIn = () => zoomTo(eye.z * 1.25), zoomOut = () => zoomTo(eye.z / 1.25)
    const commands: Record<string, () => void> = mod
      ? {
          z: e.shiftKey ? redo : undo,
          y: redo,
          a: () => setSelected(new Set(cards.map((c) => c.id))),
          d: duplicate,
          '=': zoomIn,
          '+': zoomIn,
          '-': zoomOut,
        }
      : { ' ': () => (space.current = true), delete: remove, backspace: remove, '+': zoomIn, '=': zoomIn, '-': zoomOut, 0: () => zoomTo(1), 1: () => fit() }
    const push = (x: number, y: number) => {
      const step = e.altKey ? 1 : GRID
      const own = [...selected].filter((id) => byId.has(id))
      if (!own.length) moveEye({ ...eye, x: eye.x - x * 80, y: eye.y - y * 80 })
      else if (e.shiftKey) commit((b) => patchNodes(b, new Map(own.map((id) => [id, { width: Math.max(40, byId.get(id)!.width + x * step), height: Math.max(40, byId.get(id)!.height + y * step) }]))))
      else commit((b) => patchNodes(b, new Map([...withContents(cards, own)].map((id) => [id, { x: byId.get(id)!.x + x * step, y: byId.get(id)!.y + y * step }]))))
    }
    if (commands[key]) commands[key]()
    else if (mod) return
    else if (arrow) push(arrow[0], arrow[1])
    else if (key === 'escape' && selected.size) setSelected(none)
    else if (key === 'enter' && only) {
      if (byId.has(only)) open(only)
      else setEditing(only)
    } else if (key === 'tab') {
      const next = nextCard(cards, only, e.shiftKey)
      if (!next) return // past the last card: on to the buttons
      setSelected(new Set([next.id]))
      reveal(next)
    } else return
    e.preventDefault()
  }

  const onCopy = (e: React.ClipboardEvent, cut = false) => {
    if (e.target !== stage.current) return
    const { nodes, edges } = picked()
    if (!nodes.length) return
    const text = nodes.map((n) => (n.type === 'file' ? String(n.file) : n.type === 'link' ? String(n.url) : String(n.text ?? n.label ?? ''))).join('\n\n')
    clipboard = { nodes, edges, text }
    e.clipboardData.setData('text/plain', text)
    e.preventDefault()
    if (cut) remove()
  }
  const onPaste = (e: React.ClipboardEvent) => {
    if (e.target !== stage.current) return
    e.preventDefault()
    const v = visible(live.current.eye, live.current.size, 0)
    const at = mouse.current && holds(v, mouse.current.x, mouse.current.y) ? mouse.current : middle()
    const files = [...e.clipboardData.files]
    if (files.length) return void addFiles(files, at)
    const text = e.clipboardData.getData('text/plain').replace(/\r\n?/g, '\n')
    if (clipboard && clipboard.text === text) {
      const b = boundsOf(clipboard.nodes)!
      const c = copyItems(clipboard.nodes, clipboard.edges, snapped(at.x - b.x - b.width / 2), snapped(at.y - b.y - b.height / 2))
      return add(c.nodes, c.edges)
    }
    if (/^https?:\/\/\S+$/.test(text.trim())) addLink(at, text.trim())
    else if (text.trim()) addText(at, text.trim())
  }

  const onDrop = (e: React.DragEvent) => {
    e.preventDefault()
    const at = toWorld(e.clientX, e.clientY)
    const own = e.dataTransfer.getData('application/x-synapse')
    if (own) {
      const item = JSON.parse(own) as { kind: string; id?: number; path?: string }
      const note = tree.notes.find((n) => n.id === item.id)
      if (item.kind === 'note' && note) addNotes([note], at)
      else if (item.kind === 'canvas' && item.path && item.path !== path) addCanvas(item.path, at)
      return
    }
    const files = [...e.dataTransfer.files]
    const url = e.dataTransfer.getData('text/uri-list').split('\n').find((l) => l && !l.startsWith('#'))
    if (files.length) void addFiles(files, at)
    else if (url && safeHref(url)) addLink(at, url.trim())
    else if (e.dataTransfer.getData('text/plain').trim()) addText(at, e.dataTransfer.getData('text/plain').trim())
  }

  // ---- the page -----------------------------------------------------------------------

  const rename = async () => {
    const wanted = title.trim()
    const old = canvasTitle(path)
    if (!wanted || wanted === old) return setTitle(old)
    try {
      await flush()
      const to = (await canvasApi.move(path, parentOf(path), wanted)).path
      const e = eyes.get(path)
      if (e) eyes.set(to, e)
      props.onMoved(to)
    } catch {
      setTitle(old)
      setMessage(t('Der Name konnte nicht geändert werden.'))
    }
  }

  const view = visible(eye, size, 200 / eye.z)
  const small = eye.z < TEXT_ZOOM
  const onScreen = cards.filter((c) => touches(c, view) || editing === c.id)
  const chosen = [...selected].map((id) => byId.get(id)).filter((c): c is CardNode => !!c)
  const chosenArrow = selected.size === 1 ? arrows.find((a) => selected.has(a.id)) : undefined
  const only = chosen.length === 1 && selected.size === 1 ? chosen[0] : undefined
  const dragging = !!draft || !!frame || !!line
  const barAt = boundsOf(chosen.length ? chosen : chosenArrow ? [{ ...curveOf(chosenArrow, byId.get(chosenArrow.fromNode)!, byId.get(chosenArrow.toNode)!).middle, width: 1, height: 1 }] : [])
  const barPlace = barAt && { left: Math.min(size.width - 170, Math.max(170, (barAt.x + barAt.width / 2) * eye.z + eye.x)), top: Math.min(size.height - 120, Math.max(54, barAt.y * eye.z + eye.y - 16 - (chosen.some((c) => c.type === 'group') ? 26 : 0))) }

  const tool = (icon: IconName, label: string, run: () => void, disabled = false, words = false) => (
    <button className={words ? 'cv-tool words' : 'cv-tool'} title={label} aria-label={label} disabled={disabled} onClick={run}><Icon name={icon} />{words && <span>{label}</span>}</button>
  )
  const saveLabel = { saved: '', dirty: t('Bearbeitet'), saving: t('Speichert…'), error: t('Nicht gespeichert – neuer Versuch…'), gone: '' }[state]

  if (problem)
    return (
      <div className="scroll">
        <div className="empty-state">
          <p>{problem === 'missing' ? t('Diese Leinwand gibt es nicht mehr.') : t('Diese Datei ist keine lesbare Leinwand. Synapse lässt sie, wie sie ist.')}</p>
          <button className="btn" onClick={() => props.onOpenFolder(parentOf(path))}>{t('Zurück')}</button>
        </div>
      </div>
    )

  return (
    <div className="cv-page">
      <div className="note-top cv-top">
        {phone && <button className="icon-btn" title={t('Zurück')} aria-label={t('Zurück')} onClick={props.onBack}><Icon name="back" /></button>}
        {!phone && <Crumbs folder={parentOf(path)} tree={tree} onFolder={props.onOpenFolder} onNote={onOpenNote} />}
        <input
          className="cv-name"
          value={title}
          aria-label={t('Name der Leinwand')}
          onChange={(e) => setTitle(e.target.value)}
          onBlur={rename}
          onKeyDown={(e) => {
            if (e.key === 'Enter') e.currentTarget.blur()
            if (e.key === 'Escape') setTitle(canvasTitle(path))
          }}
        />
        <span className="save-state" role="status">{saveLabel}</span>
        <button className="icon-btn" title={t('Rückgängig (Strg+Z)')} disabled={!steps.undo} onClick={undo}><Icon name="undo" /></button>
        {!phone && <button className="icon-btn" title={t('Wiederholen (Strg+Umschalt+Z)')} disabled={!steps.redo} onClick={redo}><Icon name="redo" /></button>}
        {phone
          ? <MoreMenu items={[
              !!steps.redo && { icon: 'redo', label: t('Wiederholen'), run: redo },
              { icon: 'trash', label: t('Leinwand löschen'), danger: true, run: () => props.onDelete(path) },
            ]} />
          : <button className="icon-btn" title={t('Leinwand löschen')} onClick={() => props.onDelete(path)}><Icon name="trash" /></button>}
      </div>
      {state === 'gone' && (
        <div className="hist-restored" role="alert">
          {t('Die Datei dieser Leinwand gibt es nicht mehr.')}
          <button className="btn small" onClick={() => saveAsNew(parentOf(path), title).then(props.onMoved).catch(() => setMessage(t('Das hat nicht geklappt. Versuche es noch einmal.')))}>{t('Neu speichern')}</button>
        </div>
      )}
      {notice && <div className="hist-restored" role="status">{notice}<button className="icon-btn" title={t('Ausblenden')} onClick={dismiss}><Icon name="x" /></button></div>}

      <div
        ref={stage}
        className={`cv-stage ${dragging ? 'busy' : ''}`}
        tabIndex={0}
        role="listbox"
        aria-multiselectable="true"
        aria-label={t('Leinwand {title}. Tab wählt Karten, Pfeiltasten verschieben, Enter öffnet.', { title })}
        aria-activedescendant={only ? `cv-${only.id}` : undefined}
        style={{ backgroundSize: `${GRID * eye.z * (eye.z < 0.5 ? 4 : 1)}px ${GRID * eye.z * (eye.z < 0.5 ? 4 : 1)}px`, backgroundPosition: `${eye.x}px ${eye.y}px` }}
        onPointerDown={onPointerDown}
        onPointerMove={onPointerMove}
        onPointerUp={onPointerUp}
        onPointerCancel={(e) => {
          pointers.current.delete(e.pointerId)
          reset()
        }}
        onKeyDown={onKeyDown}
        onKeyUp={(e) => e.key === ' ' && (space.current = false)}
        onBlur={() => (space.current = false)}
        onCopy={(e) => onCopy(e)}
        onCut={(e) => onCopy(e, true)}
        onPaste={onPaste}
        onDragOver={(e) => {
          e.preventDefault()
          e.dataTransfer.dropEffect = e.dataTransfer.types.includes('application/x-synapse') ? 'move' : 'copy'
        }}
        onDrop={onDrop}
      >
        <div className="cv-world" style={{ transform: `translate(${eye.x}px, ${eye.y}px) scale(${eye.z})`, '--cv-u': 1 / eye.z } as React.CSSProperties}>
          {onScreen.filter((c) => c.type === 'group').map((c) => (
            <CardView key={c.id} card={c} selected={selected.has(c.id)} alone={only === c && !dragging} editing={editing === c.id} small={small} onEdited={(v) => edited(c.id, v)} />
          ))}
          <svg className="cv-arrows" width="1" height="1" aria-hidden="true">
            {arrows.map((a) => {
              const from = byId.get(a.fromNode)!, to = byId.get(a.toNode)!
              if (!touches(boundsOf([from, to])!, view)) return null
              const c = curveOf(a, from, to)
              return (
                <g key={a.id} data-arrow={a.id} className={selected.has(a.id) ? 'on' : ''} style={{ '--cv-c': colorOf(a.color) } as React.CSSProperties}>
                  <path className="hit" d={c.d} />
                  <path className="line" d={c.d} />
                  {(a.toEnd ?? 'arrow') !== 'none' && <polygon points={head(c.to, c.toAngle)} />}
                  {(a.fromEnd ?? 'none') !== 'none' && <polygon points={head(c.from, c.fromAngle)} />}
                </g>
              )
            })}
            {line && <NewArrow line={line} over={line.over ? byId.get(line.over) : undefined} />}
          </svg>
          {onScreen.filter((c) => c.type !== 'group').map((c) => (
            <CardView key={c.id} card={c} note={noteOf(c)} selected={selected.has(c.id) || line?.over === c.id} alone={only === c && !dragging} editing={editing === c.id} small={small} onEdited={(v) => edited(c.id, v)} />
          ))}
          {arrows.map((a) => {
            const typing = editing === a.id
            if (!typing && (!a.label || small)) return null
            const m = curveOf(a, byId.get(a.fromNode)!, byId.get(a.toNode)!).middle
            if (!typing && !holds(view, m.x, m.y)) return null
            return (
              <div key={a.id} className="cv-arrow-label" data-arrow={a.id} style={{ left: m.x, top: m.y }}>
                {typing ? <EditField value={String(a.label ?? '')} placeholder={t('Beschriftung')} onDone={(v) => edited(a.id, v)} /> : String(a.label)}
              </div>
            )
          })}
          {lines.map((l) => <i key={l.x !== undefined ? 'x' : 'y'} className="cv-guide" style={l.x !== undefined ? { left: l.x, top: view.y, width: 1 / eye.z, height: view.height } : { top: l.y, left: view.x, height: 1 / eye.z, width: view.width }} />)}
          {frame && <div className="cv-frame" style={{ left: frame.x, top: frame.y, width: frame.width, height: frame.height, borderWidth: 1 / eye.z }} />}
        </div>
      </div>

      {board && !cards.length && !editing && (
        <div className="cv-empty">
          <Icon name="canvas" />
          <p>{t('Ordne hier Notizen, Text, Bilder und Links frei an.')}</p>
          <p className="muted">{phone ? t('Nimm die Knöpfe unten.') : t('Doppelklicke auf eine freie Stelle für eine Textkarte oder ziehe Notizen aus der Seitenleiste hierher.')}</p>
        </div>
      )}

      {barPlace && !dragging && !editing && (
        <div className="cv-bar cv-choice" role="toolbar" aria-label={t('Auswahl')} style={phone ? undefined : barPlace}>
          {COLORS.map((c) => (
            <button key={c} className={`cv-color ${(only ?? chosenArrow)?.color === c ? 'on' : ''}`} style={{ '--cv-c': `var(--cv-${c})` } as React.CSSProperties} title={COLOR_NAME[c]} aria-label={COLOR_NAME[c]} onClick={() => paint((only ?? chosenArrow)?.color === c ? undefined : c)} />
          ))}
          <i className="cv-sep" />
          {(chosenArrow || (only && only.type !== 'file')) && tool('edit', chosenArrow ? t('Beschriften') : t('Bearbeiten'), () => setEditing((only ?? chosenArrow)!.id))}
          {only && (noteOf(only) || (only.type === 'file' && (isPdf(String(only.file)) || isCanvas(String(only.file)))) || only.type === 'link') && tool('play', t('Öffnen'), () => open(only.id))}
          {chosenArrow && tool('swap', t('Pfeilspitzen wechseln'), () => {
            // → , ← , ↔ and a plain line, one after the other
            const now = `${(chosenArrow.fromEnd ?? 'none') !== 'none'}${(chosenArrow.toEnd ?? 'arrow') !== 'none'}`
            const [fromEnd, toEnd] = { falsetrue: ['arrow', 'none'], truefalse: ['arrow', undefined], truetrue: [undefined, 'none'], falsefalse: [undefined, undefined] }[now] as (string | undefined)[]
            commit((b) => patchEdge(b, chosenArrow.id, { fromEnd, toEnd }))
          })}
          {chosen.length === 2 && tool('link', t('Mit Pfeil verbinden'), () => connect(chosen[0].id, chosen[1].id))}
          {chosen.length > 1 && tool('frame', t('Gruppieren'), addGroup)}
          {tool('trash', t('Löschen (Entf)'), remove)}
        </div>
      )}

      {!(phone && barPlace && !dragging) && <div className="cv-bar cv-tools" role="toolbar" aria-label={t('Werkzeuge')}>
        {tool('text', t('Text'), () => addText(), false, !phone)}
        {tool('note', t('Notiz'), () => setPicking(true), false, !phone)}
        {tool('image', t('Bild oder PDF'), pickFiles, false, !phone)}
        {phone ? (
          <MoreMenu items={[
            { icon: 'link', label: t('Weblink'), run: () => addLink() },
            { icon: 'frame', label: t('Gruppe'), run: addGroup },
          ]} />
        ) : <>{tool('link', t('Weblink'), () => addLink(), false, !phone)}
        {tool('frame', t('Gruppe'), addGroup, false, !phone)}
        <i className="cv-sep" />
        {tool('minus', t('Verkleinern'), () => zoomTo(eye.z / 1.25))}
        <button className="cv-tool cv-percent" title={t('Auf 100 %')} onClick={() => zoomTo(1)}>{Math.round(eye.z * 100)} %</button>
        {tool('plus', t('Vergrößern'), () => zoomTo(eye.z * 1.25))}</>}
        {tool('fit', t('Alles zeigen (1)'), () => fit())}
      </div>}
      <div className="cv-say" aria-live="polite">{only ? cardName(only, noteOf(only)) : selected.size > 1 ? t('{n} Karten ausgewählt', { n: selected.size }) : ''}</div>
      {message && <div className="cv-message" role="status">{message}</div>}
      {picking && (
        <PickNote
          notes={tree.notes}
          onClose={() => setPicking(false)}
          onPick={(list) => {
            setPicking(false)
            addNotes(list)
          }}
        />
      )}
    </div>
  )
}

const COLOR_NAME: Record<string, string> = { 1: t('Rot'), 2: t('Orange'), 3: t('Gelb'), 4: t('Grün'), 5: t('Türkis'), 6: t('Violett') }

/** The part of the canvas on the screen, `more` units larger on every side. */
function visible(eye: Eye, size: { width: number; height: number }, more: number): Rect {
  return { x: -eye.x / eye.z - more, y: -eye.y / eye.z - more, width: size.width / eye.z + 2 * more, height: size.height / eye.z + 2 * more }
}

const OUT: Record<Side, Point> = { top: { x: 0, y: -1 }, right: { x: 1, y: 0 }, bottom: { x: 0, y: 1 }, left: { x: -1, y: 0 } }
function NewArrow({ line, over }: { line: Line; over?: CardNode }) {
  const from = sidePoint(line.from, line.side)
  const side = over && nearestSide(over, line.to)
  const back = side ? OUT[side] : { x: -OUT[line.side].x, y: -OUT[line.side].y }
  const c = curveBetween(from, OUT[line.side], over && side ? sidePoint(over, side) : line.to, back)
  return (
    <g className="on">
      <path className="line" d={c.d} />
      <polygon points={head(c.to, c.toAngle)} />
    </g>
  )
}
