import type { Editor } from '@tiptap/react'
import type { Doc } from '../editor/doc'

/**
 * Brings the editor to `next` by replacing only the blocks that differ. The cursor stays where it is,
 * and undo still works for what was typed. Returns false if that is not possible.
 */
export function updateEditor(editor: Editor, next: Doc): boolean {
  if (editor.isDestroyed) return false
  try {
    const target = editor.schema.nodeFromJSON(next)
    target.check()
    const old = editor.state.doc
    const a = Array.from({ length: old.childCount }, (_, i) => old.child(i))
    const b = Array.from({ length: target.childCount }, (_, i) => target.child(i))
    let head = 0
    while (head < a.length && head < b.length && a[head].eq(b[head])) head++
    let ae = a.length
    let be = b.length
    while (ae > head && be > head && a[ae - 1].eq(b[be - 1])) {
      ae--
      be--
    }
    if ((ae - head) * (be - head) > 250_000) return false

    // longest common part of what is left
    const n = ae - head
    const m = be - head
    const best = Array.from({ length: n + 1 }, () => new Uint32Array(m + 1))
    for (let i = n - 1; i >= 0; i--)
      for (let j = m - 1; j >= 0; j--)
        best[i][j] = a[head + i].eq(b[head + j]) ? best[i + 1][j + 1] + 1 : Math.max(best[i + 1][j], best[i][j + 1])

    const starts: number[] = [0]
    for (const node of a) starts.push(starts[starts.length - 1] + node.nodeSize)
    const edits: { from: number; to: number; nodes: typeof b }[] = []
    let open: (typeof edits)[number] | null = null
    for (let i = 0, j = 0; i < n || j < m; ) {
      if (i < n && j < m && a[head + i].eq(b[head + j])) {
        open = null
        i++
        j++
        continue
      }
      if (!open) edits.push((open = { from: starts[head + i], to: starts[head + i], nodes: [] }))
      if (j >= m || (i < n && best[i + 1][j] >= best[i][j + 1])) open.to = starts[head + ++i]
      else open.nodes.push(b[head + j++])
    }
    const tr = editor.state.tr
    for (const e of edits.reverse()) {
      if (e.nodes.length) tr.replaceWith(e.from, e.to, e.nodes)
      else tr.delete(e.from, e.to)
    }
    if (!tr.doc.eq(target)) return false
    // what sync brought is no edit of this person: do not save it again, do not undo it
    editor.view.dispatch(tr.setMeta('preventUpdate', true).setMeta('addToHistory', false))
    return true
  } catch {
    return false
  }
}
