import { isPhone } from '../useMedia'
import { useBack } from '../back'
import { Fragment, useEffect, useMemo, useRef, useState } from 'react'
import { titleOf, type CanvasSummary, type NoteSummary } from '../api'
import { useCanvasSearch } from '../canvas/search'
import { Icon, type IconName } from './Icons'
import { escapeSnippet, fuzzy, recentNotes, useSearch } from './search'
import { parentOf } from './tree'
import { t } from '../i18n'

export interface Command {
  id: string
  title: string
  icon: IconName
  /** more words it is found by */
  keywords?: string
  run: () => void
}

interface Item {
  key: string
  group: string
  title: string
  icon: IconName
  hint?: string
  snippet?: string
  run: () => void
}

interface Props {
  notes: NoteSummary[]
  canvases: CanvasSummary[]
  /** the note already open is not offered first */
  current?: number
  commands: Command[]
  onOpenNote: (id: number) => void
  onOpenCanvas: (path: string) => void
  onCreate: (title: string) => void
  onClose: () => void
}

/** Jump to any note or command from the keyboard. */
export default function Palette({ notes, canvases, current, commands, onOpenNote, onOpenCanvas, onCreate, onClose }: Props) {
  const [query, setQuery] = useState('')
  const [picked, setPicked] = useState<string | null>(null) // by key, so late search hits don't move the selection
  const hits = useSearch(query)
  const canvasHits = useCanvasSearch(query)
  const before = useRef(document.activeElement as HTMLElement | null)
  const listRef = useRef<HTMLUListElement>(null)

  const items = useMemo((): Item[] => {
    const q = query.trim()
    const recent = recentNotes()
    const rank = new Map(recent.map((id, i) => [id, i]))
    // opened here lately, then changed lately
    const byRecency = [...notes].sort((a, b) => (rank.get(a.id) ?? 1e6) - (rank.get(b.id) ?? 1e6) || b.updated_at - a.updated_at)
    const note = (n: NoteSummary, group: string): Item => ({
      key: `n${n.id}`, group, title: titleOf(n.title), icon: 'note', hint: parentOf(n.path), run: () => onOpenNote(n.id),
    })
    const canvas = (c: { path: string; title: string; snippet?: string }, group: string): Item => ({
      key: `c${c.path}`, group, title: c.title, icon: 'canvas', hint: parentOf(c.path), snippet: c.snippet, run: () => onOpenCanvas(c.path),
    })
    const command = (c: Command): Item => ({ key: c.id, group: t('Befehle'), title: c.title, icon: c.icon, run: c.run })
    if (!q) return [...byRecency.filter((n) => n.id !== current).slice(0, 6).map((n) => note(n, t('Zuletzt geöffnet'))), ...(isPhone() ? [] : commands.map(command))]

    const best = <T,>(list: T[], score: (x: T) => number, max: number) =>
      list.map((x, i) => ({ x, i, s: score(x) })).filter((r) => r.s > 0).sort((a, b) => b.s - a.s || a.i - b.i).slice(0, max)
    const titles = best(byRecency, (n) => fuzzy(q, titleOf(n.title)), 8)
    const cmds = best(commands, (c) => Math.max(fuzzy(q, c.title), ...(c.keywords ?? '').split(' ').map((k) => (k.startsWith(q.toLowerCase()) ? 70 : 0))), 5)
    const shown = new Set(titles.map((r) => r.x.id))
    const byId = new Map(notes.map((n) => [n.id, n]))
    const noteItems = titles.map((r) => note(r.x, t('Notizen')))
    const boards = best(canvases, (c) => fuzzy(q, c.title), 4).map((r) => canvas(r.x, t('Leinwände')))
    const cmdItems = cmds.map((r) => command(r.x))
    const out = (cmds[0]?.s ?? 0) > (titles[0]?.s ?? 0) ? [...cmdItems, ...noteItems, ...boards] : [...noteItems, ...boards, ...cmdItems]
    for (const h of hits.filter((h) => !shown.has(h.id)).slice(0, 8))
      out.push({
        key: `t${h.id}`, group: t('Im Text gefunden'), title: titleOf(h.title), icon: 'text',
        snippet: h.snippet, hint: h.semantic ? t('ähnlicher Inhalt') : parentOf(byId.get(h.id)?.path ?? ''), run: () => onOpenNote(h.id),
      })
    for (const h of canvasHits.filter((h) => !out.some((i) => i.key === `c${h.path}`)).slice(0, 4)) out.push(canvas(h, t('Im Text gefunden')))
    if (!notes.some((n) => n.title.trim().toLowerCase() === q.toLowerCase()))
      out.push({ key: 'create', group: t('Neu'), title: t('Notiz „{title}“ anlegen', { title: q }), icon: 'plus', run: () => onCreate(q) })
    return out
  }, [query, notes, canvases, current, commands, hits, canvasHits, onOpenNote, onOpenCanvas, onCreate])

  const index = Math.max(0, items.findIndex((i) => i.key === picked))
  useEffect(() => {
    listRef.current?.querySelector('[aria-selected="true"]')?.scrollIntoView({ block: 'nearest' })
  }, [index, items])

  const close = () => {
    onClose()
    before.current?.focus?.()
  }
  useBack(close)
  const run = (item?: Item) => {
    if (!item) return
    onClose()
    item.run()
  }
  const onKeyDown = (e: React.KeyboardEvent) => {
    if (e.nativeEvent.isComposing) return
    const step = e.key === 'ArrowDown' ? 1 : e.key === 'ArrowUp' ? -1 : 0
    if (step && items.length) setPicked(items[(index + step + items.length) % items.length].key)
    else if (e.key === 'Enter') run(items[index])
    else if (e.key === 'Escape') close()
    else if (e.key !== 'Tab') return // Tab has nowhere to go
    e.preventDefault()
    e.stopPropagation()
  }

  return (
    <div className="modal-backdrop palette-backdrop" onMouseDown={(e) => e.target === e.currentTarget && close()}>
      <div className="palette" role="dialog" aria-modal="true" aria-label={t('Schnellsuche')} onKeyDown={onKeyDown}>
        <div className="palette-input">
          <Icon name="search" />
          <input
            autoFocus
            value={query}
            placeholder={t('Notiz oder Befehl suchen')}
            aria-label={t('Notiz oder Befehl suchen')}
            role="combobox"
            aria-expanded="true"
            aria-controls="palette-list"
            aria-activedescendant={items[index] && `palette-${items[index].key}`}
            autoComplete="off"
            spellCheck={false}
            enterKeyHint="go"
            onChange={(e) => {
              setQuery(e.target.value)
              setPicked(null)
            }}
          />
          <button className="icon-btn" aria-label={t('Schließen')} title={t('Schließen')} tabIndex={-1} onClick={close}><Icon name="x" /></button>
        </div>
        <ul id="palette-list" role="listbox" aria-label={t('Treffer')} ref={listRef}>
          {items.map((item, i) => (
            <Fragment key={item.key}>
              {item.group !== items[i - 1]?.group && <li role="presentation" className="palette-group">{item.group}</li>}
              <li
                id={`palette-${item.key}`}
                role="option"
                aria-selected={i === index}
                className={i === index ? 'on' : ''}
                onMouseMove={() => i !== index && setPicked(item.key)}
                onClick={() => run(item)}
              >
                <Icon name={item.icon} />
                <span className="palette-title">
                  {item.title}
                  {item.snippet && <span className="palette-snippet" dangerouslySetInnerHTML={{ __html: escapeSnippet(item.snippet) }} />}
                </span>
                {item.hint && <span className="palette-hint">{item.hint}</span>}
              </li>
            </Fragment>
          ))}
        </ul>
      </div>
    </div>
  )
}
