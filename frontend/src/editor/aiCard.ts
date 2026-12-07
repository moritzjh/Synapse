import { Extension } from '@tiptap/core'
import { Plugin, PluginKey, type EditorState } from '@tiptap/pm/state'
import { Decoration, DecorationSet } from '@tiptap/pm/view'
import { t } from '../i18n'

export interface CardToFill {
  /** document position right after the separator */
  pos: number
  question: string
  sep: '>>' | '::'
}

export interface AiCardOptions {
  /** null while no AI is set up: then nothing is shown */
  onFill: () => ((card: CardToFill) => void) | null
}

/** "Question >>" or "Term ::" with nothing after it, where the cursor is. */
export function cardToFill(state: EditorState): CardToFill | null {
  const { selection } = state
  if (!selection.empty) return null
  const $pos = selection.$from
  const block = $pos.parent
  if (!block.isTextblock || block.type.name === 'codeBlock') return null
  const m = /^(.*\S)\s*(>>|::)\s*$/.exec(block.textContent)
  if (!m || m[1].length < 3) return null
  // "Question >>" followed by a list is a list card: its answers are the list items
  const depth = $pos.depth
  if (depth > 0) {
    const next = $pos.node(depth - 1).maybeChild($pos.index(depth - 1) + 1)
    if (next && /list/i.test(next.type.name)) return null
  }
  return { pos: $pos.end(), question: m[1].replace(/^[-*]\s+/, ''), sep: m[2] as '>>' | '::' }
}

/**
 * A small "✦ Answer" button at the end of an unanswered card line. Clicking it
 * (or Ctrl/Cmd+J) lets the AI write the answer, using the note as context.
 */
export const AiCardFill = Extension.create<AiCardOptions>({
  name: 'aiCardFill',
  addOptions() {
    return { onFill: () => null }
  },
  addKeyboardShortcuts() {
    return {
      'Mod-j': ({ editor }) => {
        const fill = this.options.onFill()
        const card = cardToFill(editor.state)
        if (!fill || !card) return false
        fill(card)
        return true
      },
    }
  },
  addProseMirrorPlugins() {
    const options = this.options
    return [
      new Plugin({
        key: new PluginKey('aiCardFill'),
        props: {
          decorations(state) {
            const fill = options.onFill()
            const card = fill && cardToFill(state)
            if (!fill || !card) return null
            const widget = Decoration.widget(
              card.pos,
              () => {
                const b = document.createElement('button')
                b.className = 'ai-fill'
                b.type = 'button'
                b.contentEditable = 'false'
                b.title = t('Antwort von der KI vorschlagen lassen (Strg+J)')
                b.textContent = `✦ ${t('Antwort')}`
                b.addEventListener('mousedown', (e) => {
                  e.preventDefault()
                  fill(card)
                })
                return b
              },
              { side: 1, key: `fill-${card.pos}-${card.question}`, ignoreSelection: true },
            )
            return DecorationSet.create(state.doc, [widget])
          },
        },
      }),
    ]
  },
})
