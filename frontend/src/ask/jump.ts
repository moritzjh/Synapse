import { Extension, type Editor } from '@tiptap/react'
import { Plugin, PluginKey } from '@tiptap/pm/state'
import { Decoration, DecorationSet } from '@tiptap/pm/view'
import { squash } from './api'

/** Where to go in a note that is being opened. */
export interface Jump {
  text: string
  anchor: string
  heading: string
}

const hitKey = new PluginKey<DecorationSet>('sourceHit')

/** Marks blocks for a moment. A decoration, because the editor undoes classes set on its elements. */
export const SourceHit = Extension.create({
  name: 'sourceHit',
  addProseMirrorPlugins: () => [
    new Plugin<DecorationSet>({
      key: hitKey,
      state: {
        init: () => DecorationSet.empty,
        apply(tr, set) {
          const blocks = tr.getMeta(hitKey) as { from: number; to: number }[] | undefined
          return blocks ? DecorationSet.create(tr.doc, blocks.map((b) => Decoration.node(b.from, b.to, { class: 'source-hit' }))) : set.map(tr.mapping, tr.doc)
        },
      },
      props: { decorations: (state) => hitKey.getState(state) },
    }),
  ],
})

type Block = { text: string; pos: number; end: number; heading: string; isHeading: boolean }

/** The passage is text that was recognised in a picture. */
function showPicture(editor: Editor, src: string): boolean {
  let at = -1
  let end = 0
  editor.state.doc.descendants((node, pos) => {
    if (at < 0 && node.type.name === 'image' && node.attrs.src === src) [at, end] = [pos, pos + node.nodeSize]
    return at < 0
  })
  if (at < 0) return false
  const el = editor.view.nodeDOM(at)
  if (el instanceof HTMLElement) el.scrollIntoView({ block: 'center' })
  const mark = (blocks: { from: number; to: number }[]) => editor.view.dispatch(editor.state.tr.setMeta(hitKey, blocks).setMeta('addToHistory', false))
  mark([{ from: at, to: end }])
  setTimeout(() => !editor.isDestroyed && mark([]), 6000)
  return true
}

/**
 * Scrolls to a passage and marks it for a few seconds. The place is found by its text, so it
 * still works when the note was edited elsewhere. False if the passage is no longer there
 * (then it goes to its heading, if that still exists).
 */
export function showPassage(editor: Editor, jump: Jump): boolean {
  if (jump.anchor.startsWith('/uploads/')) return showPicture(editor, jump.anchor)
  const blocks: Block[] = []
  let heading = ''
  editor.state.doc.descendants((node, pos) => {
    if (!node.isTextblock) return true
    const text = squash(node.textBetween(0, node.content.size, ' ', (leaf) => String(leaf.attrs.latex ?? ' ')))
    if (node.type.name === 'heading') heading = text
    if (text) blocks.push({ text, pos, end: pos + node.nodeSize, heading, isHeading: node.type.name === 'heading' })
    return false
  })
  const passage = squash(jump.text)
  const anchor = squash(jump.anchor)
  const under = squash(jump.heading)
  const starts = (b: Block) => !b.isHeading && !!anchor && (b.text.startsWith(anchor) || (b.text.length > 3 && anchor.startsWith(b.text)))
  let first = blocks.findIndex((b) => starts(b) && b.heading === under)
  if (first < 0) first = blocks.findIndex(starts)
  // the start was edited, or the passage begins in the middle of a long paragraph
  if (first < 0) first = blocks.findIndex((b) => b.text.length > 15 && (passage.includes(b.text) || b.text.includes(passage.slice(0, 60))))
  const found = first >= 0
  if (!found) first = under ? blocks.findIndex((b) => b.isHeading && b.text === under) : -1
  if (first < 0) return false

  const marked = [blocks[first]]
  for (let i = first + 1; found && i < blocks.length && !blocks[i].isHeading && passage.includes(blocks[i].text); i++) marked.push(blocks[i])
  const top = editor.view.nodeDOM(marked[0].pos)
  if (top instanceof HTMLElement) {
    const toggle = top.closest('.toggle')
    if (toggle && !toggle.classList.contains('is-open')) toggle.querySelector('button')?.click()
    top.scrollIntoView({ block: marked.length > 6 ? 'start' : 'center' })
  }
  const mark = (list: Block[]) => editor.view.dispatch(editor.state.tr.setMeta(hitKey, list.map((b) => ({ from: b.pos, to: b.end }))).setMeta('addToHistory', false))
  mark(marked)
  setTimeout(() => !editor.isDestroyed && mark([]), 6000)
  return found
}
