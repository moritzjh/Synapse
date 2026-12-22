import MoreMenu from './MoreMenu'
import BarEnd from './BarEnd'
import { usePhone } from '../useMedia'
import { useEffect, useMemo, useState } from 'react'
import { api, cardApi, titleOf, type ReviewStats, type Tree } from '../api'
import Crumbs from './Crumbs'
import { FolderGlyph, FolderPicker } from './FolderIcon'
import { Icon } from './Icons'
import { baseOf, buildTree, parentOf, type TreeNode } from './tree'
import { locale, t } from '../i18n'

interface Props {
  path: string
  tree: Tree
  onFolder: (path: string) => void
  onNote: (id: number) => void
  onCanvas: (path: string) => void
  onCreateCanvas: (folder: string) => void
  onCreateNote: (where: { folder?: string }) => void
  onStudy: (path: string, name: string) => void
  onChanged: () => void
}

const dateFmt = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'short', year: 'numeric' })

const folderCount = (n: number) => (n === 1 ? t('1 Ordner') : t('{n} Ordner', { n }))
const noteCount = (n: number) => (n === 1 ? t('1 Notiz') : t('{n} Notizen', { n }))
const cardCount = (n: number) => (n === 1 ? t('1 Karte') : t('{n} Karten', { n }))

function find(nodes: TreeNode[], key: string): TreeNode | undefined {
  for (const n of nodes) {
    if (n.kind === 'folder' && n.key === key) return n
    const hit = find(n.children, key)
    if (hit) return hit
  }
}

/** A folder opened in the main area: its subfolders and notes, colour/emoji, and studying its cards. */
export default function FolderPage({ path, tree, onFolder, onNote, onCanvas, onCreateCanvas, onCreateNote, onStudy, onChanged }: Props) {
  const nodes = useMemo(() => buildTree(tree), [tree])
  const folder = path ? find(nodes, path) : undefined
  const children = path ? folder?.children ?? [] : nodes
  const name = path ? baseOf(path) : t('Notizen')
  const meta = tree.folder_meta?.[path]
  const phone = usePhone()
  const [picking, setPicking] = useState(false)
  const [stats, setStats] = useState<ReviewStats | null>(null)

  const inside = tree.notes.filter((n) => !path || n.path.startsWith(path + '/'))
  const subfolders = children.filter((c) => c.kind === 'folder')
  const notes = children.filter((c) => c.kind === 'note')
  const canvases = (tree.canvases ?? []).filter((c) => parentOf(c.path) === path)

  useEffect(() => {
    cardApi.stats(0, path).then(setStats).catch(() => setStats(null))
  }, [path, tree])

  if (path && !folder) {
    return (
      <div className="scroll">
        <div className="empty-state">
          <p>{t('Diesen Ordner gibt es nicht mehr.')}</p>
          <button className="btn" onClick={() => onFolder(parentOf(path))}>{t('Zurück')}</button>
        </div>
      </div>
    )
  }

  const newFolder = async () => {
    const n = prompt(t('Name des Unterordners'))
    if (!n?.trim()) return
    await api.createFolder(path ? `${path}/${n.trim()}` : n.trim())
    onChanged()
  }

  const count = (node: TreeNode) => {
    const notesIn = tree.notes.filter((n) => n.path.startsWith(node.key + '/')).length
    const folders = node.children.filter((c) => c.kind === 'folder').length
    return [folders && folderCount(folders), noteCount(notesIn)]
      .filter(Boolean)
      .join(' · ')
  }
  const toStudy = stats ? stats.due + stats.new : 0

  return (
    <div className="scroll">
      <BarEnd>
        <MoreMenu items={[
          { icon: 'canvas', label: t('Neue Leinwand'), run: () => onCreateCanvas(path) },
          { icon: 'folder', label: t('Neuer Unterordner'), run: newFolder },
          !!path && { icon: 'edit', label: t('Farbe und Symbol ändern'), run: () => setPicking(true) },
        ]} />
      </BarEnd>
      <div className="note-top">
        <Crumbs folder={path} tree={tree} onFolder={onFolder} onNote={onNote} currentIsLast />
      </div>
      <div className="page folder-page">
        <div className="folder-head">
          {path ? (
            <div className="folder-icon-wrap">
              <button className="folder-big" onClick={() => setPicking((p) => !p)} title={t('Farbe und Symbol ändern')}>
                <FolderGlyph meta={meta} />
              </button>
              {picking && (
                <FolderPicker
                  meta={meta}
                  onClose={() => setPicking(false)}
                  onChange={async (m) => {
                    await api.setFolderMeta(path, m)
                    onChanged()
                  }}
                />
              )}
            </div>
          ) : (
            <span className="folder-big static"><Icon name="note" /></span>
          )}
          <h1 className="page-title">{name}</h1>
        </div>

        <div className="folder-bar">
          <span className="muted">
            {subfolders.length > 0 && `${folderCount(subfolders.length)} · `}
            {noteCount(inside.length)}
            {stats && stats.total > 0 && ` · ${cardCount(stats.total)}`}
          </span>
          <span className="folder-actions">
            {!phone && <><button className="btn ghost" onClick={() => onCreateNote({ folder: path || undefined })}>
              <Icon name="plus" /> {t('Notiz')}
            </button>
            <button className="btn ghost" onClick={() => onCreateCanvas(path)}>
              <Icon name="canvas" /> {t('Leinwand')}
            </button>
            <button className="btn ghost" onClick={newFolder}>
              <Icon name="folder" /> {t('Unterordner')}
            </button></>}
            {stats && stats.total > 0 && (
              <button className="btn study-btn" onClick={() => onStudy(path, name)}>
                <Icon name="cards" /> {t('Lernen')}
                {toStudy > 0 && <span className="study-btn-count">{toStudy}</span>}
              </button>
            )}
          </span>
        </div>

        {subfolders.length > 0 && (
          <div className="folder-grid">
            {subfolders.map((f) => (
              <button key={f.key} className="folder-tile" onClick={() => onFolder(f.key)}>
                <FolderGlyph meta={tree.folder_meta?.[f.key]} />
                <span className="folder-tile-name">{f.name}</span>
                <span className="folder-tile-sub">{count(f)}</span>
              </button>
            ))}
          </div>
        )}

        {notes.length > 0 && (
          <ul className="folder-notes">
            {notes.map((n) => (
              <li key={n.key}>
                <button onClick={() => onNote(n.note!.id)}>
                  <Icon name="note" />
                  <span className={`folder-note-title ${n.note!.title.trim() ? '' : 'muted'}`}>{titleOf(n.note!.title)}</span>
                  {n.children.length > 0 && <span className="folder-note-sub">{n.children.length === 1 ? t('1 Unterseite') : t('{n} Unterseiten', { n: n.children.length })}</span>}
                  <span className="folder-note-date">{dateFmt.format(n.note!.updated_at)}</span>
                </button>
              </li>
            ))}
          </ul>
        )}

        {canvases.length > 0 && (
          <ul className="folder-notes">
            {canvases.map((c) => (
              <li key={c.path}>
                <button onClick={() => onCanvas(c.path)}>
                  <Icon name="canvas" />
                  <span className="folder-note-title">{c.title}</span>
                  <span className="folder-note-date">{dateFmt.format(c.updated_at)}</span>
                </button>
              </li>
            ))}
          </ul>
        )}

        {!subfolders.length && !notes.length && !canvases.length && (
          <div className="folder-empty">
            <p>{t('Dieser Ordner ist leer.')}</p>
            <button className="btn" onClick={() => onCreateNote({ folder: path || undefined })}>{t('Erste Notiz anlegen')}</button>
          </div>
        )}
      </div>
    </div>
  )
}
