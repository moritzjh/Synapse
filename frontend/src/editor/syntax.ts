import { Extension } from '@tiptap/core'
import { Plugin, PluginKey, TextSelection, type EditorState } from '@tiptap/pm/state'
import { Decoration, DecorationSet, type EditorView } from '@tiptap/pm/view'
import type { Node as PMNode } from '@tiptap/pm/model'
import { api, type NoteSummary } from '../api'
import { toDoc } from './doc'
import { lower, mentions, titlesOf, type Mention, type Titles } from './mentions'
import { t } from '../i18n'

export interface SyntaxOptions {
  onOpenLink: (title: string) => void
  getNotes: () => NoteSummary[]
  /** title of the note being edited – never suggested as a link to itself */
  getSelfTitle: () => string
}

/**
 * Live preview for the plain-text syntax Synapse stores (and Obsidian reads):
 *
 *   [[Note]] / [[Note|Alias]]   → link text only; brackets appear while the cursor is inside
 *   Question >> Answer          → card row with an arrow pill instead of ">>"
 *   Term :: Definition          → card row with a two-way pill
 *   Question >>  + list below   → list card, the list is marked as answers
 *   {{gap}}                     → highlighted gap without braces
 *
 * The source text never changes, so Markdown files stay readable and editable.
 */

const FORMULA = '\uFFFC' // stands for one: unlike other things in a line it can be part of a cloze
const WIKILINK = /\[\[([^\]\n\uFFFC]+?)\]\]/g
const CLOZE = /\{\{([^}\n]+?)\}\}/g
const SEPARATORS = [
  { sep: '>>', kind: 'basic', pill: '→' },
  { sep: '::', kind: 'reverse', pill: '⇄' },
] as const

interface BlockText {
  text: string
  /** position of every character of `text`, counted from the block */
  pos: number[]
  /** titles in lower case this block links to */
  links: string[]
  /** `text` with links masked, for plain mentions */
  masked: string
  mentions?: { of: Titles; found: Mention[] }
}

// ProseMirror keeps the blocks that were not changed, so after a key only one has to be read again.
const read = new WeakMap<PMNode, BlockText>()

function blockText(node: PMNode): BlockText {
  const known = read.get(node)
  if (known) return known
  const links: string[] = []
  let text = ''
  const pos: number[] = []
  node.forEach((child, offset) => {
    const at = 1 + offset
    if (child.isText) {
      for (const m of child.text!.matchAll(WIKILINK)) links.push(lower(m[1].split(/[|#]/)[0].trim()))
      if (child.marks.some((m) => m.type.name === 'code')) {
        // inline code is never syntax: mask it
        for (let i = 0; i < child.text!.length; i++) {
          text += '\u0000'
          pos.push(at + i)
        }
      } else {
        for (let i = 0; i < child.text!.length; i++) {
          text += child.text![i]
          pos.push(at + i)
        }
      }
    } else {
      if (child.type.name === 'pageLink') links.push(linkedPage(child))
      text += child.type.name === 'inlineMath' ? FORMULA : '\n'
      pos.push(at)
    }
  })
  const block = { text, pos, links, masked: text.replace(WIKILINK, (m) => '\u0000'.repeat(m.length)) }
  read.set(node, block)
  return block
}

/**
 * The brackets of a link or cloze are hidden until the cursor is in it. Whoever goes to where its text ends or begins
 * means the place beside it, not the one inside the brackets, or the next letters would become part of the link.
 */
function beside(old: EditorState, state: EditorState): number | null {
  const { $from, empty } = state.selection
  if (!empty || !$from.parent.isTextblock || $from.parent.type.name === 'codeBlock') return null
  const start = $from.before(), { text, pos } = blockText($from.parent)
  const at = (i: number) => (i < pos.length ? start + pos[i] : $from.end())
  for (const m of [...text.matchAll(WIKILINK), ...text.matchAll(CLOZE)]) {
    const s = m.index, e = s + m[0].length, from = at(s), to = at(e), here = $from.pos
    if (here <= from || here >= to) continue
    if (old.selection.to >= from && old.selection.from <= to) return null // it was open already
    const alias = m[0].startsWith('[[') ? m[0].lastIndexOf('|') : -1
    if (here >= at(e - 2)) return to
    return here <= at(alias > 0 ? s + alias + 1 : s + 2) ? from : null
  }
  return null
}

const linkedPage = (n: PMNode) => lower(String(n.attrs.title ?? ''))

/** Same rule as the backend: the separator must stand on its own ("a >> b", "a >>"). */
function findSeparator(text: string, sep: string) {
  for (let i = text.indexOf(sep); i !== -1; i = text.indexOf(sep, i + 1)) {
    const after = i + sep.length
    if (i > 0 && text[i - 1] === ' ' && (after === text.length || text[after] === ' ' || text[after] === '\n')) return i
  }
  return -1
}

function pill(symbol: string, title: string) {
  const el = document.createElement('span')
  el.className = 'card-pill'
  el.textContent = symbol
  el.title = title
  el.contentEditable = 'false'
  return el
}

export function decorate(state: EditorState, notes: NoteSummary[], selfTitle: string): DecorationSet {
  const { doc, selection } = state
  const titles = titlesOf(notes)

  // Titles this note already links to are not suggested again; each other title only at its first mention.
  const linked = new Set<string>([lower(selfTitle.trim())])
  doc.descendants((n) => {
    if (n.isTextblock) for (const l of blockText(n).links) linked.add(l)
    else if (n.type.name === 'pageLink') linked.add(linkedPage(n))
    return !n.isTextblock
  })
  const suggested = new Set<string>()
  const decos: Decoration[] = []
  const hide = (from: number, to: number) => from < to && decos.push(Decoration.inline(from, to, { class: 'syn-hide' }))
  const cursorIn = (from: number, to: number) => selection.from >= from && selection.to <= to

  doc.descendants((node, pos, parent, index) => {
    if (node.type.name === 'codeBlock') return false
    if (!node.isTextblock) return
    const block = blockText(node)
    const { text } = block
    if (!text) return false
    const at = (i: number) => pos + block.pos[i]
    const end = (i: number) => (i < text.length ? at(i) : pos + node.nodeSize - 1)
    const blockActive = cursorIn(pos, pos + node.nodeSize)

    // [[links]]
    for (const m of text.matchAll(WIKILINK)) {
      const s = m.index!, e = s + m[0].length
      const inner = m[1]
      const bar = inner.indexOf('|')
      const target = inner.split(/[|#]/)[0].trim()
      const resolved = titles.byLower.has(lower(target))
      const from = at(s), to = end(e)
      if (cursorIn(from, to)) {
        decos.push(Decoration.inline(from, to, { class: 'wikilink-raw' }))
        continue
      }
      const visibleStart = bar >= 0 ? s + 2 + bar + 1 : s + 2
      hide(at(s), at(visibleStart))
      hide(at(e - 2), to)
      decos.push(
        Decoration.inline(at(visibleStart), at(e - 2), {
          class: resolved ? 'wikilink' : 'wikilink unresolved',
          'data-target': target,
          title: resolved ? '' : t('„{target}“ anlegen', { target }),
        }),
      )
    }

    // plain mentions of other notes → dotted underline with a "link it" button on hover
    if (block.mentions?.of !== titles) block.mentions = { of: titles, found: mentions(block.masked, titles) }
    let free = 0 // what is part of one title is not looked at again
    for (const [i, fits] of block.mentions.found) {
      const key = i >= free && fits.find((l) => !linked.has(l))
      if (!key) continue
      free = i + key.length
      if (suggested.has(key)) continue
      suggested.add(key)
      const from = at(i), to = end(free)
      if (cursorIn(from, to)) continue
      decos.push(
        Decoration.inline(from, to, { class: 'link-suggest', 'data-target': titles.byLower.get(key)!, 'data-from': String(from), 'data-to': String(to) }),
      )
    }

    // {{cloze}}
    let hasCloze = false
    for (const m of text.matchAll(CLOZE)) {
      hasCloze = true
      const s = m.index!, e = s + m[0].length
      const from = at(s), to = end(e)
      if (cursorIn(from, to)) {
        decos.push(Decoration.inline(from, to, { class: 'cloze-raw' }))
        continue
      }
      hide(at(s), at(s + 2))
      hide(at(e - 2), to)
      decos.push(Decoration.inline(at(s + 2), at(e - 2), { class: 'cloze-mark' }))
    }

    // Question >> Answer / Term :: Definition
    const next = parent && index + 1 < parent.childCount ? parent.child(index + 1) : null
    let card: string | null = hasCloze ? 'cloze' : null
    if (!hasCloze) {
      for (const { sep, kind, pill: symbol } of SEPARATORS) {
        const i = findSeparator(text, sep)
        if (i < 0) continue
        const back = text.slice(i + sep.length).trim()
        const isList = !back && sep === '>>' && !!next && /List$/.test(next.type.name)
        if (!back && !isList) break
        card = isList ? 'list' : kind
        const sFrom = at(i), sTo = at(i + sep.length - 1) + 1
        if (blockActive) {
          decos.push(Decoration.inline(sFrom, sTo, { class: 'card-sep' }))
        } else {
          hide(sFrom, sTo)
          decos.push(
            Decoration.widget(sFrom, () => pill(isList ? '↓' : symbol, isList ? t('Listen-Karte') : kind === 'basic' ? t('Karteikarte') : t('Karte in beide Richtungen')), {
              side: -1,
              key: `pill-${card}`,
            }),
          )
        }
        if (i > 0) decos.push(Decoration.inline(at(0), sFrom, { class: 'card-q' }))
        if (back) decos.push(Decoration.inline(sTo, end(text.length), { class: 'card-a' }))
        if (isList) {
          const listPos = pos + node.nodeSize
          decos.push(Decoration.node(listPos, listPos + next!.nodeSize, { class: 'card-answers' }))
        }
        break
      }
    }
    if (card) decos.push(Decoration.node(pos, pos + node.nodeSize, { class: `card-line card-${card}` }))
    return false
  })
  return DecorationSet.create(doc, decos)
}

// ---- "link it" button for suggestions ------------------------------------------------

let suggestEl: HTMLButtonElement | null = null
let suggestTimer: ReturnType<typeof setTimeout> | undefined

function hideSuggestSoon() {
  clearTimeout(suggestTimer)
  suggestTimer = setTimeout(() => {
    suggestEl?.remove()
    suggestEl = null
  }, 350)
}

function showSuggest(el: HTMLElement, view: EditorView) {
  clearTimeout(suggestTimer)
  suggestEl?.remove()
  const target = el.dataset.target!
  const from = Number(el.dataset.from), to = Number(el.dataset.to)
  const r = el.getBoundingClientRect()
  const btn = document.createElement('button')
  btn.className = 'link-suggest-btn'
  btn.textContent = `↗ ${t('Mit „{target}“ verlinken', { target })}`
  btn.style.left = `${Math.min(r.left, window.innerWidth - 260)}px`
  btn.style.top = `${r.bottom + 4}px`
  btn.onmouseenter = () => clearTimeout(suggestTimer)
  btn.onmouseleave = hideSuggestSoon
  btn.onmousedown = (e) => {
    e.preventDefault()
    btn.remove()
    suggestEl = null
    // the document may have changed since the button appeared
    if (to > view.state.doc.content.size) return
    const shown = view.state.doc.textBetween(from, to)
    if (shown.toLowerCase() !== target.toLowerCase()) return
    const link = shown === target ? `[[${target}]]` : `[[${target}|${shown}]]`
    view.dispatch(view.state.tr.insertText(link, from, to))
  }
  document.body.appendChild(btn)
  suggestEl = btn
}

// ---- hover preview of linked notes ------------------------------------------------

const previewCache = new Map<number, string>()
let previewEl: HTMLDivElement | null = null
let previewTimer: ReturnType<typeof setTimeout> | undefined

let previewGen = 0 // invalidates a preview whose note is still being fetched

function hidePreview() {
  previewGen++
  clearTimeout(previewTimer)
  previewEl?.remove()
  previewEl = null
}

function showPreview(link: HTMLElement, notes: NoteSummary[]) {
  const target = link.dataset.target?.toLowerCase()
  const note = notes.find((n) => n.title.toLowerCase() === target)
  if (!note) return
  clearTimeout(previewTimer)
  previewTimer = setTimeout(async () => {
    const gen = ++previewGen
    let text = previewCache.get(note.id)
    if (text === undefined) {
      const full = await api.getNote(note.id).catch(() => null)
      text = full ? plain(toDoc(full.content)).slice(0, 420) : ''
      previewCache.set(note.id, text)
      setTimeout(() => previewCache.delete(note.id), 30_000)
    }
    if (gen !== previewGen || !link.isConnected) return // pointer left or the note changed meanwhile
    hidePreview()
    const r = link.getBoundingClientRect()
    previewEl = document.createElement('div')
    previewEl.className = 'link-preview'
    const h = document.createElement('div')
    h.className = 'link-preview-title'
    h.textContent = note.title
    const p = document.createElement('div')
    p.className = 'link-preview-body'
    p.textContent = text || t('Leere Notiz')
    previewEl.append(h, p)
    previewEl.style.left = `${Math.min(r.left, window.innerWidth - 340)}px`
    previewEl.style.top = `${r.bottom + 8}px`
    document.body.appendChild(previewEl)
  }, 350)
}

function plain(node: unknown): string {
  const n = node as { type?: string; text?: string; content?: unknown[] }
  if (n.type === 'text') return (n.text ?? '').replace(/\[\[([^\]|]+)\|?([^\]]*)\]\]/g, (_, a, b) => b || a).replace(/\{\{|\}\}/g, '')
  const inner = (n.content ?? []).map(plain).join('')
  return /paragraph|heading|listItem/.test(n.type ?? '') ? inner + ' ' : inner
}

export const SyntaxHighlight = Extension.create<SyntaxOptions>({
  name: 'synapseSyntax',
  addOptions() {
    return { onOpenLink: () => {}, getNotes: () => [], getSelfTitle: () => '' }
  },
  addProseMirrorPlugins() {
    const options = this.options
    const key = new PluginKey<DecorationSet>('synapseSyntax')
    let composing = false // a phone keyboard must not lose its word
    return [
      new Plugin<DecorationSet>({
        key,
        state: {
          init: (_, state) => decorate(state, options.getNotes(), options.getSelfTitle()),
          apply: (tr, old, _o, state) =>
            tr.docChanged || tr.selectionSet || tr.getMeta(key) ? decorate(state, options.getNotes(), options.getSelfTitle()) : old,
        },
        appendTransaction(trs, old, state) {
          if (composing || !trs.some((tr) => tr.selectionSet) || trs.some((tr) => tr.docChanged)) return null
          const to = beside(old, state)
          return to === null ? null : state.tr.setSelection(TextSelection.create(state.doc, to))
        },
        view: () => ({
          destroy() {
            hidePreview()
            suggestEl?.remove()
            suggestEl = null
          },
        }),
        props: {
          decorations(state) {
            return key.getState(state)
          },
          handleClick(_view: EditorView, _pos: number, event: MouseEvent) {
            const el = (event.target as HTMLElement).closest('.wikilink') as HTMLElement | null
            if (!el) return false
            hidePreview()
            options.onOpenLink(el.dataset.target!)
            return true
          },
          handleDOMEvents: {
            compositionstart: () => void (composing = true),
            compositionend: () => void (composing = false),
            mouseover(view, event) {
              const el = (event.target as HTMLElement).closest('.wikilink:not(.unresolved)') as HTMLElement | null
              if (el) showPreview(el, options.getNotes())
              const sug = (event.target as HTMLElement).closest('.link-suggest') as HTMLElement | null
              if (sug) showSuggest(sug, view)
              return false
            },
            mouseout(_view, event) {
              if ((event.target as HTMLElement).closest('.wikilink')) hidePreview()
              if ((event.target as HTMLElement).closest('.link-suggest')) hideSuggestSoon()
              return false
            },
          },
        },
      }),
    ]
  },
})
