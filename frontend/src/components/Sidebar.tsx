import { useEffect, useMemo, useState } from 'react'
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

export default function Sidebar({ phone, hidden, tree, view, due, status, onNavigate, onCreateNote, onDeleteNote, onCreateCanvas, onDeleteCanvas, onStudy, onImport, onToday, onSwitch, onChanged }: Props) {
  const brain = useBrain()
  const areas = useAreas()
  const has = (a: Area) => areas.includes(a) || view.kind === a
  const [query, setQuery] = useState('')
  const hits = useSearch(query)
  const canvasHits = useCanvasSearch(query)
  const [expanded, setExpanded] = useState<Set<string>>(loadExpanded)
  const [renaming, setRenaming] = useState<string | null>(null)
  const [menu, setMenu] = useState<{ node: TreeNode; x: number; y: number } | null>(null)
  const [dropTarget, setDropTarget] = useState<string | null>(null)
  const [picker, setPicker] = useState<{ key: string; x: number; y: number } | null>(null)
  const [collapsed, setCollapsed] = useState(loadCollapsed)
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

  // Drop a dragged note/folder onto a folder, onto a note (→ subpage) or the root.
  const drop = async (e: React.DragEvent, targetFolder: string) => {
    e.preventDefault()
    setDropTarget(null)
    const data = e.dataTransfer.getData('application/x-synapse')
    if (!data) return
    const item = JSON.parse(data) as { kind: 'note'; id: number } | { kind: 'canvas'; path: string } | { kind: 'folder'; key: string }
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

  const renderNode = (node: TreeNode, depth: number): React.ReactNode => {
    const open = expanded.has(node.key)
    const hasChildren = node.children.length > 0
    const isNote = node.kind === 'note'
    const isCanvas = node.kind === 'canvas'
    const active = isCanvas ? node.key === selectedCanvas : isNote ? node.note!.id === selected : node.key === selectedFolder
    return (
      <li key={`${node.kind}:${node.key}`}>
        <div
          className={`tree-row ${active ? 'active' : ''} ${dropTarget === node.key ? 'drop' : ''}`}
          style={{ paddingLeft: 6 + depth * 14 }}
          draggable={renaming !== node.key}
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
          tabIndex={0}
          onKeyDown={(e) => {
            if (e.target !== e.currentTarget) return // keys typed in the rename field or on inner buttons
            if (e.key === 'Enter' || e.key === ' ') {
              e.preventDefault()
              e.currentTarget.click()
            } else if (e.key === 'ArrowRight' && !open) toggle(node.key)
            else if (e.key === 'ArrowLeft' && open) toggle(node.key)
          }}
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
              title={isNote ? t('Karten dieser Notiz lernen') : t('Karten dieses Ordners lernen')}
              onClick={() => onStudy(isNote ? node.note!.path : node.key, node.name)}
            >
              <Icon name="cards" />
            </button>}
            {!isCanvas && <button
              className="icon-btn"
              title={isNote ? t('Unterseite anlegen') : t('Notiz in diesem Ordner')}
              onClick={() => {
                setExpanded((x) => new Set([...x, node.key]))
                onCreateNote(isNote ? { parentId: node.note!.id } : { folder: node.key })
              }}
            >
              <Icon name="plus" />
            </button>}
            <button className="icon-btn" title={t('Mehr')} onClick={(e) => setMenu({ node, x: e.clientX, y: e.clientY })}>
              <Icon name="more" />
            </button>
          </span>
        </div>
        {open && hasChildren && <ul>{node.children.map((c) => renderNode(c, depth + 1))}</ul>}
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

  const toggleLabel = collapsed ? t('Seitenleiste einblenden (Strg+\\)') : t('Seitenleiste ausblenden (Strg+\\)')
  const indexing = status?.semantic.enabled && status.semantic.pending > 0

  if (collapsed && !phone) {
    const railItem = (kind: 'graph' | 'review' | 'exams' | 'ask' | 'brain' | 'wiki' | 'settings', icon: 'graph' | 'cards' | 'calendar' | 'chat' | 'layers' | 'book' | 'gear', label: string, badge?: number) => (
      <button className={`rail-item ${view.kind === kind ? 'active' : ''}`} title={label} onClick={() => onNavigate({ kind } as View)}>
        <Icon name={icon} />
        {kind === 'settings' && syncDot}
        {!!badge && <span className="rail-badge">{badge > 99 ? '99+' : badge}</span>}
      </button>
    )
    return (
      <aside className="sidebar rail">
        <button className="rail-item" title={toggleLabel} onClick={() => setCollapsed(false)}>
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
    <aside className="sidebar" inert={hidden}>
      <div className="brand">
        <button className="brand-home" title={t('Startseite')} onClick={() => onNavigate({ kind: 'home' })}><span className="brand-dot" /> Synapse</button>
        {!phone && (
          <button className="icon-btn brand-toggle" title={toggleLabel} onClick={() => setCollapsed(true)}>
            <Icon name="sidebar" />
          </button>
        )}
      </div>
      <label className="side-search">
        <Icon name="search" />
        <input placeholder={t('Suchen')} value={query} onChange={(e) => setQuery(e.target.value)} />
        {!phone && !query && (
          <button className="side-kbd" title={t('Schnellsuche: zu Notizen und Befehlen springen')} onClick={onSwitch}>{PALETTE_KEY}</button>
        )}
      </label>
      <nav className="nav">
        <button className={`nav-item ${todayOpen ? 'active' : ''}`} title={t('Notiz für heute öffnen')} onClick={onToday}>
          <Icon name="journal" />
          {t('Heute')}
        </button>
        {nav('review', 'cards', t('Lernen'), due)}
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
            <button className="icon-btn" title={t('Importieren (Anki, Quizlet, Notion, Word, PDF …)')} onClick={onImport}>
              <Icon name="import" />
            </button>
            <button className="icon-btn" title={t('Neue Leinwand')} onClick={() => onCreateCanvas()}>
              <Icon name="canvas" />
            </button>
            <button className="icon-btn" title={t('Neuer Ordner')} onClick={() => newFolder('')}>
              <Icon name="folder" />
            </button>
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
        <ul className="tree" role="tree" {...dropProps('')}>
          {nodes.map((n) => renderNode(n, 0))}
        </ul>
      )}

      {menu && (
        <div className="context-menu" style={{ left: menu.x, top: menu.y }} onClick={(e) => e.stopPropagation()}>
          {menu.node.kind === 'canvas' ? (
            <>
              <button onClick={() => { setMenu(null); setRenaming(menu.node.key) }}>{t('Umbenennen')}</button>
              {parentOf(menu.node.key) && <button onClick={() => { setMenu(null); void moveCanvas(menu.node.key, '', menu.node.name) }}>{t('Nach oben verschieben')}</button>}
              <hr />
              <button className="danger" onClick={() => { setMenu(null); onDeleteCanvas(menu.node.key) }}>{t('Löschen')}</button>
            </>
          ) : menu.node.kind === 'folder' ? (
            <>
              <button onClick={() => { setMenu(null); onCreateNote({ folder: menu.node.key }) }}>{t('Neue Notiz')}</button>
              <button onClick={() => { setMenu(null); onCreateCanvas(menu.node.key) }}>{t('Neue Leinwand')}</button>
              <button onClick={() => { setMenu(null); newFolder(menu.node.key) }}>{t('Neuer Unterordner')}</button>
              <button onClick={() => { setMenu(null); setRenaming(menu.node.key) }}>{t('Umbenennen')}</button>
              <button onClick={() => { setMenu(null); setPicker({ key: menu.node.key, x: menu.x, y: menu.y }) }}>{t('Farbe & Symbol')}</button>
              <button onClick={() => { setMenu(null); onStudy(menu.node.key, menu.node.name) }}>{t('Karten lernen')}</button>
              <hr />
              <button className="danger" onClick={() => { setMenu(null); deleteFolder(menu.node.key) }}>{t('Löschen')}</button>
            </>
          ) : (
            <>
              <button onClick={() => { setMenu(null); onCreateNote({ parentId: menu.node.note!.id }) }}>{t('Unterseite anlegen')}</button>
              <button onClick={() => { setMenu(null); newFolder(parentOf(menu.node.key)) }}>{t('Neuer Ordner daneben')}</button>
              <button onClick={() => { setMenu(null); onNavigate({ kind: 'graph', focus: menu.node.note!.id }) }}>{t('Lokaler Graph')}</button>
              <button onClick={() => { setMenu(null); onNavigate({ kind: 'note', id: menu.node.note!.id, history: true }) }}>{t('Verlauf')}</button>
              <button onClick={() => { setMenu(null); onStudy(menu.node.note!.path, menu.node.name) }}>{t('Karten lernen')}</button>
              {parentOf(menu.node.key) && (
                <button onClick={async () => { setMenu(null); await api.moveNote(menu.node.note!.id, ''); onChanged() }}>
                  {t('Nach oben verschieben')}
                </button>
              )}
              <hr />
              <button className="danger" onClick={() => { setMenu(null); deleteNote(menu.node.note!.id, menu.node.name) }}>{t('Löschen')}</button>
            </>
          )}
        </div>
      )}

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
          <div className="lang-switch" title={t('Sprache')}>
            {(['de', 'en'] as const).map((l) => (
              <button key={l} className={lang === l ? 'on' : ''} onClick={() => lang !== l && setLang(l)}>
                {l.toUpperCase()}
              </button>
            ))}
          </div>
        </div>
      </div>
    </aside>
  )
}
