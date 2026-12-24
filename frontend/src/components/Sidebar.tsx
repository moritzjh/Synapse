import ContextMenu, { type ContextItem } from './ContextMenu'
import { useLongPress } from './useLongPress'
import MoreMenu from './MoreMenu'
import { useEffect, useMemo, useRef, useState, type TouchEvent } from 'react'
import { api, titleOf, type Status, type Tree } from '../api'
import { isoDay } from './daily'
import { FolderGlyph, FolderPicker } from './FolderIcon'
import type { View } from '../App'
import { useAreas, type Area } from './areas'
import { Icon } from './Icons'
import { escapeSnippet, PALETTE_KEY, useSearch } from './search'
import { canvasApi } from '../canvas/api'
import { canvasTitle } from '../canvas/names'
import { useCanvasSearch } from '../canvas/search'
import { ancestors, baseOf, buildTree, parentOf, type TreeNode } from './tree'
import { lang, setLang, t } from '../i18n'
import { useSyncAttention } from '../sync/api'
import { useBrain } from '../brain/api'
import { CAPTURE_KEY, openCapture } from '../brain/Capture'
import OcrProgress from '../ocr/OcrProgress'

interface Props {
  /** Shown as a drawer: never collapsed to the icon rail. */
  phone?: boolean
  /** The drawer is closed. */
  hidden?: boolean
  /** The page wants the room: only the icons, until they are opened. */
  slim?: boolean
  tree: Tree
  view: View
  due: number
  status: Status | null
  onNavigate: (v: View) => void
  onCreateNote: (where?: { folder?: string; parentId?: number }) => void
  onDeleteNote: (id: number) => void
  onCreateCanvas: (folder?: string) => void
  onDeleteCanvas: (path: string) => void
  onStudy: (path: string, name: string) => void
  onImport: () => void
  onToday: () => void
  /** opens the quick switcher */
  onSwitch: () => void
  onChanged: () => void
}

const EXPANDED_KEY = 'synapse.expanded'
const COLLAPSED_KEY = 'synapse.sidebar-collapsed'

function loadCollapsed(): boolean {
  try {
    return localStorage.getItem(COLLAPSED_KEY) === '1'
  } catch {
    return false
  }
}

function loadExpanded(): Set<string> {
  try {
    return new Set(JSON.parse(localStorage.getItem(EXPANDED_KEY) ?? '[]'))
  } catch {
    return new Set()
  }
}

export default function Sidebar({ phone, hidden, slim, tree, view, due, status, onNavigate, onCreateNote, onDeleteNote, onCreateCanvas, onDeleteCanvas, onStudy, onImport, onToday, onSwitch, onChanged }: Props) {
  const brain = useBrain()
  const areas = useAreas()
  const has = (a: Area) => areas.includes(a) || view.kind === a
  const [query, setQuery] = useState('')
  const hits = useSearch(query)
  const canvasHits = useCanvasSearch(query)
  const [expanded, setExpanded] = useState<Set<string>>(loadExpanded)
  const [renaming, setRenaming] = useState<string | null>(null)
  const [menu, setMenu] = useState<{ node: TreeNode; x: number; y: number; moving?: boolean } | null>(null)
  const held = useRef<TreeNode | null>(null)
  const press = useLongPress((x, y) => held.current && setMenu({ node: held.current, x, y }))
  const [dropTarget, setDropTarget] = useState<string | null>(null)
  const [picker, setPicker] = useState<{ key: string; x: number; y: number } | null>(null)
  const [at, setAt] = useState<string | null>(null) // the entry the keyboard was on last
  const [collapsed, setCollapsed] = useState(loadCollapsed)
  const [wide, setWide] = useState(false) // opened although the page wants the room
  useEffect(() => setWide(false), [slim])
  const nodes = useMemo(() => buildTree(tree), [tree])
  const selected = view.kind === 'note' ? view.id : null
  const todayOpen = selected !== null && tree.notes.find((n) => n.id === selected)?.title === isoDay()
  const selectedFolder = view.kind === 'folder' ? view.path : null
  const selectedCanvas = view.kind === 'canvas' ? view.path : null

  useEffect(() => {
    try {
      localStorage.setItem(EXPANDED_KEY, JSON.stringify([...expanded]))
    } catch {
      /* private mode */
    }
  }, [expanded])

  useEffect(() => {
    try {
      localStorage.setItem(COLLAPSED_KEY, collapsed ? '1' : '0')
    } catch {
      /* private mode */
    }
  }, [collapsed])

  // Ctrl/Cmd+\ shows or hides the sidebar
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if ((e.ctrlKey || e.metaKey) && e.key === '\\') {
        e.preventDefault()
        setCollapsed((c) => !c)
      }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [])

  // Reveal the open note or folder in the tree.
  useEffect(() => {
    const key = selectedFolder ?? selectedCanvas ?? tree.notes.find((n) => n.id === selected)?.path?.replace(/\.md$/, '')
    if (!key) return
    const need = ancestors(key)
    setExpanded((e) => (need.every((k) => e.has(k)) ? e : new Set([...e, ...need])))
  }, [selected, selectedFolder, selectedCanvas, tree.notes])

  useEffect(() => {
    if (!menu) return
    const close = () => setMenu(null)
    window.addEventListener('click', close)
    return () => window.removeEventListener('click', close)
  }, [menu])

  const toggle = (key: string) =>
    setExpanded((e) => {
      const n = new Set(e)
      if (n.has(key)) n.delete(key)
      else n.add(key)
      return n
    })

  const newFolder = async (parent: string) => {
    const name = prompt(t('Name des Ordners'))
    if (!name?.trim()) return
    const { path } = await api.createFolder(parent ? `${parent}/${name.trim()}` : name.trim())
    setExpanded((e) => new Set([...e, parent, path]))
    onChanged()
  }

  /** Moves a folder; a canvas that is open in it stays open. */
  const moveFolder = async (from: string, to: string) => {
    const { path } = await api.renameFolder(from, to)
    if (selectedCanvas?.startsWith(from + '/')) onNavigate({ kind: 'canvas', path: path + selectedCanvas.slice(from.length) })
  }
  const moveCanvas = async (path: string, folder: string, title: string) => {
    const to = (await canvasApi.move(path, folder, title)).path
    if (selectedCanvas === path) onNavigate({ kind: 'canvas', path: to })
    onChanged()
  }

  const renameFolder = async (key: string, name: string) => {
    setRenaming(null)
    if (key.endsWith('.canvas') && tree.canvases?.some((c) => c.path === key)) {
      if (name.trim() && name.trim() !== canvasTitle(key)) await moveCanvas(key, parentOf(key), name.trim())
      return
    }
    if (!name.trim() || name.trim() === baseOf(key)) return
    const parent = parentOf(key)
    await moveFolder(key, parent ? `${parent}/${name.trim()}` : name.trim())
    onChanged()
  }

  const deleteNote = (id: number, name: string) => {
    if (confirm(t('„{name}“ löschen? (Die Datei landet im Papierkorb .trash)', { name }))) onDeleteNote(id)
  }

  const deleteFolder = async (key: string) => {
    if (!confirm(t('Ordner „{name}“ mit allen Notizen löschen? (Dateien landen im Papierkorb .trash)', { name: baseOf(key) }))) return
    await api.deleteFolder(key)
    if (selectedFolder && (selectedFolder === key || selectedFolder.startsWith(key + '/'))) onNavigate({ kind: 'folder', path: parentOf(key) })
    onChanged()
  }

  type Item = { kind: 'note'; id: number } | { kind: 'canvas'; path: string } | { kind: 'folder'; key: string }
  // Drop a dragged note/folder onto a folder, onto a note (→ subpage) or the root.
  const drop = (e: React.DragEvent, targetFolder: string) => {
    e.preventDefault()
    setDropTarget(null)
    const data = e.dataTransfer.getData('application/x-synapse')
    if (data) void move(JSON.parse(data) as Item, targetFolder)
  }
  const move = async (item: Item, targetFolder: string) => {
    if (item.kind === 'note') {
      await api.moveNote(item.id, targetFolder)
    } else if (item.kind === 'canvas') {
      if (parentOf(item.path) !== targetFolder) await moveCanvas(item.path, targetFolder, canvasTitle(item.path))
    } else {
      if (targetFolder === item.key || targetFolder.startsWith(item.key + '/')) return
      if (parentOf(item.key) === targetFolder) return
      await moveFolder(item.key, targetFolder ? `${targetFolder}/${baseOf(item.key)}` : baseOf(item.key))
    }
    if (targetFolder) setExpanded((x) => new Set([...x, targetFolder]))
    onChanged()
  }

  const dropProps = (target: string) => ({
    onDragOver: (e: React.DragEvent) => {
      if (!e.dataTransfer.types.includes('application/x-synapse')) return
      e.preventDefault()
      e.stopPropagation()
      setDropTarget(target)
    },
    onDragLeave: () => setDropTarget((t) => (t === target ? null : t)),
    onDrop: (e: React.DragEvent) => {
      e.stopPropagation()
      drop(e, target)
    },
  })

  /** Every folder it can go to, for those who do not drag. */
  const placesFor = (node: TreeNode): ContextItem[] => {
    const { key } = node
    const item: Item = node.kind === 'note' ? { kind: 'note', id: node.note!.id } : node.kind === 'canvas' ? { kind: 'canvas', path: key } : { kind: 'folder', key }
    return ['', ...tree.folders]
      .filter((f) => f !== parentOf(key) && f !== key && !f.startsWith(key + '/'))
      .map((f) => ({ label: f.split('/').join(' › ') || t('Oberste Ebene'), run: () => void move(item, f) }))
  }

  const menuOf = (node: TreeNode, x: number, y: number): (ContextItem | false)[] => {
    const { key, name } = node
    const toFolder = placesFor(node).length > 0 && { label: t('Verschieben…'), run: () => setMenu({ node, x, y, moving: true }) }
    if (node.kind === 'canvas')
      return [
        { label: t('Umbenennen'), run: () => setRenaming(key) },
        toFolder,
        { label: t('Löschen'), danger: true, run: () => onDeleteCanvas(key) },
      ]
    if (node.kind === 'folder')
      return [
        { label: t('Neue Notiz'), run: () => onCreateNote({ folder: key }) },
        { label: t('Neue Leinwand'), run: () => onCreateCanvas(key) },
        { label: t('Neuer Unterordner'), run: () => void newFolder(key) },
        { label: t('Umbenennen'), run: () => setRenaming(key) },
        toFolder,
        { label: t('Farbe & Symbol'), run: () => setPicker({ key, x, y }) },
        { label: t('Karten lernen'), run: () => onStudy(key, name) },
        { label: t('Löschen'), danger: true, run: () => void deleteFolder(key) },
      ]
    const { id, path } = node.note!
    return [
      { label: t('Unterseite anlegen'), run: () => onCreateNote({ parentId: id }) },
      { label: t('Neuer Ordner daneben'), run: () => void newFolder(parentOf(key)) },
      { label: t('Lokaler Graph'), run: () => onNavigate({ kind: 'graph', focus: id }) },
      { label: t('Verlauf'), run: () => onNavigate({ kind: 'note', id, history: true }) },
      { label: t('Karten lernen'), run: () => onStudy(path, name) },
      toFolder,
      { label: t('Löschen'), danger: true, run: () => deleteNote(id, name) },
    ]
  }

  // One entry of the list is reached with Tab, the arrow keys go on from there. Otherwise 500 notes are 500 stops.
  const rows: string[] = []
  const collect = (list: TreeNode[]) => list.forEach((n) => (rows.push(n.key), expanded.has(n.key) && collect(n.children)))
  collect(nodes)
  const shown = selectedFolder ?? selectedCanvas ?? tree.notes.find((n) => n.id === selected)?.path?.replace(/\.md$/, '')
  const stop = [at, shown].find((k) => k && rows.includes(k)) ?? rows[0]
  const rowKeys = (e: React.KeyboardEvent<HTMLElement>, node: TreeNode) => {
    if (e.target !== e.currentTarget) return // keys typed in the rename field or on inner buttons
    const all = [...e.currentTarget.closest('.tree')!.querySelectorAll<HTMLElement>('.tree-row')]
    const i = all.indexOf(e.currentTarget)
    const isOpen = expanded.has(node.key)
    const folds = node.children.length > 0 || node.kind === 'folder'
    if (e.key === 'Enter' || e.key === ' ') e.currentTarget.click()
    else if (e.key === 'ArrowDown') all[i + 1]?.focus()
    else if (e.key === 'ArrowUp') all[i - 1]?.focus()
    else if (e.key === 'Home') all[0].focus()
    else if (e.key === 'End') all[all.length - 1].focus()
    else if ((e.key === 'ArrowRight' && folds && !isOpen) || (e.key === 'ArrowLeft' && folds && isOpen)) toggle(node.key)
    else if (e.key === 'ArrowRight' && node.children.length) all[i + 1]?.focus()
    else if (e.key === 'ArrowLeft') e.currentTarget.closest('ul')?.parentElement?.querySelector<HTMLElement>(':scope > .tree-row')?.focus()
    else if (e.key === 'F2' && node.kind !== 'note') setRenaming(node.key)
    else if (e.key.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey) {
      // a letter goes to the next name that starts with it
      const from = [...all.slice(i + 1), ...all.slice(0, i)]
      from.find((row) => row.innerText.trim().toLowerCase().startsWith(e.key.toLowerCase()))?.focus()
    } else return
    e.preventDefault()
  }

  const renderNode = (node: TreeNode, depth: number): React.ReactNode => {
    const open = expanded.has(node.key)
    const hasChildren = node.children.length > 0
    const reach = node.key === stop ? 0 : -1
    const isNote = node.kind === 'note'
    const isCanvas = node.kind === 'canvas'
    const active = isCanvas ? node.key === selectedCanvas : isNote ? node.note!.id === selected : node.key === selectedFolder
    return (
      <li key={`${node.kind}:${node.key}`} role="none">
        <div
          className={`tree-row ${active ? 'active' : ''} ${dropTarget === node.key ? 'drop' : ''}`}
          style={{ paddingLeft: 6 + depth * 14 }}
          draggable={!phone && renaming !== node.key} // on a phone holding opens the menu, which has "Verschieben…"
          onDragStart={(e) => {
            e.dataTransfer.setData(
              'application/x-synapse',
              JSON.stringify(isCanvas ? { kind: 'canvas', path: node.key } : isNote ? { kind: 'note', id: node.note!.id } : { kind: 'folder', key: node.key }),
            )
            e.dataTransfer.effectAllowed = 'move'
          }}
          {...dropProps(isCanvas ? parentOf(node.key) : node.key)}
          role="treeitem"
          aria-selected={active}
          aria-expanded={hasChildren || node.kind === 'folder' ? open : undefined}
          tabIndex={reach}
          onFocus={() => setAt(node.key)}
          onKeyDown={(e) => rowKeys(e, node)}
          onClick={() => {
            if (isNote) return onNavigate({ kind: 'note', id: node.note!.id })
            if (isCanvas) return onNavigate({ kind: 'canvas', path: node.key })
            onNavigate({ kind: 'folder', path: node.key })
            setExpanded((x) => new Set([...x, node.key]))
          }}
          onContextMenu={(e) => {
            e.preventDefault()
            setMenu({ node, x: e.clientX, y: e.clientY })
          }}
          {...(phone && { ...press, onTouchStart: (e: TouchEvent) => ((held.current = node), press.onTouchStart(e)) })}
        >
          <button
            className={`twisty ${open ? 'open' : ''} ${hasChildren || node.kind === 'folder' ? '' : 'leaf'}`}
            onClick={(e) => {
              e.stopPropagation()
              toggle(node.key)
            }}
            tabIndex={-1}
            aria-label={open ? t('Zuklappen') : t('Aufklappen')}
          >
            <Icon name="chevron" />
          </button>
          <span className="tree-icon">
            {isCanvas ? <Icon name="canvas" /> : isNote ? <Icon name="note" /> : <FolderGlyph meta={tree.folder_meta?.[node.key]} />}
          </span>
          {renaming === node.key ? (
            <input
              className="tree-rename"
              defaultValue={node.name}
              autoFocus
              onClick={(e) => e.stopPropagation()}
              onBlur={(e) => renameFolder(node.key, e.target.value)}
              onKeyDown={(e) => {
                if (e.key === 'Enter') (e.target as HTMLInputElement).blur()
                if (e.key === 'Escape') setRenaming(null)
              }}
            />
          ) : (
            <span className={`tree-name ${isNote && !node.note!.title.trim() ? 'untitled' : ''}`}>{node.name}</span>
          )}
          <span className="tree-actions" onClick={(e) => e.stopPropagation()}>
            {!isCanvas && <button
              className="icon-btn"
              tabIndex={reach}
              title={isNote ? t('Karten dieser Notiz lernen') : t('Karten dieses Ordners lernen')}
              onClick={() => onStudy(isNote ? node.note!.path : node.key, node.name)}
            >
              <Icon name="cards" />
            </button>}
            {!isCanvas && <button
              className="icon-btn"
              tabIndex={reach}
              title={isNote ? t('Unterseite anlegen') : t('Notiz in diesem Ordner')}
              onClick={() => {
                setExpanded((x) => new Set([...x, node.key]))
                onCreateNote(isNote ? { parentId: node.note!.id } : { folder: node.key })
              }}
            >
              <Icon name="plus" />
            </button>}
            <button className="icon-btn" tabIndex={reach} title={t('Mehr')} aria-haspopup="menu" onClick={(e) => {
              const r = e.currentTarget.getBoundingClientRect()
              setMenu({ node, x: r.left, y: r.bottom + 4 })
            }}>
              <Icon name="more" />
            </button>
          </span>
        </div>
        {open && hasChildren && <ul role="group">{node.children.map((c) => renderNode(c, depth + 1))}</ul>}
      </li>
    )
  }

  const syncHint = t('Synchronisieren braucht deine Aufmerksamkeit')
  const syncDot = useSyncAttention() && <span className="nav-dot" role="img" title={syncHint} aria-label={syncHint} />
  const nav = (kind: 'graph' | 'review' | 'exams' | 'ask' | 'brain' | 'wiki' | 'settings', icon: 'graph' | 'cards' | 'calendar' | 'chat' | 'layers' | 'book' | 'gear', label: string, badge?: number) => (
    <button className={`nav-item ${view.kind === kind ? 'active' : ''}`} onClick={() => onNavigate({ kind } as View)}>
      <Icon name={icon} />
      {label}
      {!!badge && <span className="badge">{badge}</span>}
    </button>
  )

  const rail = !phone && (collapsed || (!!slim && !wide))
  const toggleLabel = rail ? t('Seitenleiste einblenden (Strg+\\)') : t('Seitenleiste ausblenden (Strg+\\)')
  const indexing = status?.semantic.enabled && status.semantic.pending > 0

  if (rail) {
    const railItem = (kind: 'graph' | 'review' | 'exams' | 'ask' | 'brain' | 'wiki' | 'settings', icon: 'graph' | 'cards' | 'calendar' | 'chat' | 'layers' | 'book' | 'gear', label: string, badge?: number) => (
      <button className={`rail-item ${view.kind === kind ? 'active' : ''}`} title={label} onClick={() => onNavigate({ kind } as View)}>
        <Icon name={icon} />
        {kind === 'settings' && syncDot}
        {!!badge && <span className="rail-badge">{badge > 99 ? '99+' : badge}</span>}
      </button>
    )
    return (
      <aside className="sidebar rail" aria-label={t('Seitenleiste')}>
        <button className="rail-item" title={toggleLabel} onClick={() => (setCollapsed(false), setWide(true))}>
          <Icon name="sidebar" />
        </button>
        <button className="rail-item" title={`${t('Schnellsuche')} (${PALETTE_KEY})`} onClick={onSwitch}>
          <Icon name="search" />
        </button>
        <button className={`rail-item ${todayOpen ? 'active' : ''}`} title={t('Heute')} onClick={onToday}>
          <Icon name="journal" />
        </button>
        {railItem('review', 'cards', t('Lernen'), due)}
        {has('exams') && railItem('exams', 'calendar', t('Prüfungen'))}
        {has('ask') && railItem('ask', 'chat', t('Notizen fragen'))}
        {has('graph') && railItem('graph', 'graph', t('Graph'))}
        {brain.on && railItem('brain', 'layers', t('Zweites Gehirn'), brain.inbox.length)}
        {brain.wiki && railItem('wiki', 'book', t('KI-Wiki'))}
        {brain.on && (
          <button className="rail-item" title={`${t('Gedanke festhalten')} (${CAPTURE_KEY})`} onClick={openCapture}>
            <Icon name="inbox" />
          </button>
        )}
        <button className="rail-item" title={t('Neue Notiz')} onClick={() => onCreateNote()}>
          <Icon name="plus" />
        </button>
        <span className="rail-spacer" />
        {railItem('settings', 'gear', t('Einstellungen'))}
      </aside>
    )
  }

  return (
    <aside className="sidebar" aria-label={t('Seitenleiste')} inert={hidden}>
      {!phone && <div className="brand">
        <button className="brand-home" title={t('Startseite')} onClick={() => onNavigate({ kind: 'home' })}><span className="brand-dot" /> Synapse</button>
        <button className="icon-btn brand-toggle" title={toggleLabel} onClick={() => setCollapsed(true)}>
          <Icon name="sidebar" />
        </button>
      </div>}
      <label className="side-search">
        <Icon name="search" />
        <input placeholder={t('Suchen')} aria-label={t('Suchen')} value={query} onChange={(e) => setQuery(e.target.value)} onKeyDown={(e) => e.key === 'Escape' && setQuery('')} />
        {!phone && !query && (
          <button className="side-kbd" title={t('Schnellsuche: zu Notizen und Befehlen springen')} onClick={onSwitch}>{PALETTE_KEY}</button>
        )}
      </label>
      <nav className="nav" aria-label={t('Hauptmenü')}>
        <button className={`nav-item ${todayOpen ? 'active' : ''}`} title={t('Notiz für heute öffnen')} onClick={onToday}>
          <Icon name="journal" />
          {phone ? t('Tagesnotiz') : t('Heute')}
        </button>
        {!phone && nav('review', 'cards', t('Lernen'), due)}
        {has('exams') && nav('exams', 'calendar', t('Prüfungen'))}
        {has('ask') && nav('ask', 'chat', t('Notizen fragen'))}
        {has('graph') && nav('graph', 'graph', t('Graph'))}
        {brain.on && nav('brain', 'layers', t('Zweites Gehirn'), brain.inbox.length)}
        {brain.wiki && nav('wiki', 'book', t('KI-Wiki'))}
        {brain.on && (
          <button className="nav-item" title={CAPTURE_KEY} onClick={openCapture}>
            <Icon name="inbox" />
            {t('Gedanke festhalten')}
          </button>
        )}
      </nav>

      <div className={`side-section ${dropTarget === '' ? 'drop' : ''}`} {...dropProps('')}>
        <span>{query.trim() ? t('Treffer') : t('Notizen')}</span>
        {!query.trim() && (
          <span className="side-section-actions">
            <MoreMenu items={[
              { icon: 'folder', label: t('Neuer Ordner'), run: () => void newFolder('') },
              { icon: 'canvas', label: t('Neue Leinwand'), run: () => onCreateCanvas() },
              { icon: 'import', label: t('Importieren'), title: t('Importieren (Anki, Quizlet, Notion, Word, PDF …)'), run: onImport },
            ]} />
            <button className="icon-btn" title={t('Neue Notiz')} onClick={() => onCreateNote()}>
              <Icon name="plus" />
            </button>
          </span>
        )}
      </div>

      {query.trim() ? (
        <ul className="note-list">
          {hits.map((n) => (
            <li key={n.id} className={n.id === selected ? 'selected' : ''}>
              <button onClick={() => onNavigate({ kind: 'note', id: n.id })} title={titleOf(n.title)}>
                {titleOf(n.title)}
                {n.snippet && <span className="snippet" dangerouslySetInnerHTML={{ __html: escapeSnippet(n.snippet) }} />}
                {n.semantic && <span className="snippet">{t('ähnlicher Inhalt')}</span>}
              </button>
            </li>
          ))}
          {canvasHits.map((c) => (
            <li key={c.path} className={c.path === selectedCanvas ? 'selected' : ''}>
              <button onClick={() => onNavigate({ kind: 'canvas', path: c.path })} title={c.title}>
                <Icon name="canvas" /> {c.title}
                {c.snippet && <span className="snippet" dangerouslySetInnerHTML={{ __html: escapeSnippet(c.snippet) }} />}
              </button>
            </li>
          ))}
          {hits.length + canvasHits.length === 0 && <li className="muted" style={{ padding: '4px 10px' }}>{t('Nichts gefunden')}</li>}
        </ul>
      ) : (
        <ul className="tree" {...(nodes.length ? { role: 'tree', 'aria-label': t('Notizen') } : {})} {...dropProps('')}>
          {nodes.map((n) => renderNode(n, 0))}
        </ul>
      )}

      {menu && <ContextMenu key={String(menu.moving)} x={menu.x} y={menu.y} label={menu.moving ? t('Verschieben…') : menu.node.name} items={menu.moving ? placesFor(menu.node) : menuOf(menu.node, menu.x, menu.y)} onClose={() => setMenu(null)} />}

      {picker && (
        <div className="picker-anchor" style={{ left: Math.min(picker.x, 250), top: Math.min(picker.y, window.innerHeight - 330) }}>
          <FolderPicker
            meta={tree.folder_meta?.[picker.key]}
            onClose={() => setPicker(null)}
            onChange={async (m) => {
              await api.setFolderMeta(picker.key, m)
              onChanged()
            }}
          />
        </div>
      )}

      <div className="side-footer">
        <OcrProgress active={!phone} />
        {indexing && (
          <div className="side-status" title={status?.semantic.model}>
            <span className="side-status-dot" />
            {t('Notizen werden verknüpft … {n} übrig', { n: status!.semantic.pending })}
          </div>
        )}
        <div className="side-footer-row">
          <button
            className={`nav-item side-settings ${view.kind === 'settings' ? 'active' : ''}`}
            title={status ? t('Notizordner: {path}', { path: status.vault }) : undefined}
            onClick={() => onNavigate({ kind: 'settings' })}
          >
            <Icon name="gear" />
            {t('Einstellungen')}
            {syncDot}
          </button>
          <button className={`icon-btn ${view.kind === 'trash' ? 'on' : ''}`} title={t('Papierkorb')} onClick={() => onNavigate({ kind: 'trash' })}>
            <Icon name="trash" />
          </button>
          {/* later it is in the settings; now somebody may be looking for it who cannot read the rest */}
          {!phone && status && !tree.notes.length && <div className="lang-switch" title={t('Sprache')}>
            {(['de', 'en'] as const).map((l) => (
              <button key={l} className={lang === l ? 'on' : ''} onClick={() => lang !== l && setLang(l)}>
                {l.toUpperCase()}
              </button>
            ))}
          </div>}
        </div>
      </div>
    </aside>
  )
}
