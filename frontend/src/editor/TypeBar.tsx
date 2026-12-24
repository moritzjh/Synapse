import { useEditorState, type Editor } from '@tiptap/react'
import { Icon, type IconName } from '../components/Icons'
import { t } from '../i18n'

/** Above the keyboard on the screen, while writing: what is hard to type there. With text selected the format menu takes its place. */
export default function TypeBar({ editor }: { editor: Editor }) {
  const { on, canUndo } = useEditorState({
    editor,
    selector: ({ editor: e }) => ({ on: e.isFocused && e.state.selection.empty && !e.isActive('codeBlock'), canUndo: e.can().undo() }),
  })
  if (!on) return null
  const before = () => editor.state.selection.$from.parent.textBetween(0, editor.state.selection.$from.parentOffset)
  const type = (text: string) => editor.chain().focus().command(({ tr }) => !!tr.insertText(text)).run()
  const space = () => (/\S$/.test(before()) ? ' ' : '')
  /** The line so far becomes the question; on an empty line there is the form. */
  const card = () => {
    if (!before().trim() || /(^|\s)(>>|::)(\s|$)/.test(editor.state.selection.$from.parent.textContent)) editor.view.dom.dispatchEvent(new Event('add-card'))
    else type(`${space()}>> `)
  }
  const button = (icon: IconName, label: string, run: () => void, off = false) => (
    // mousedown: the editor keeps the focus, and with it the keyboard stays
    <button disabled={off} aria-label={label} onMouseDown={(e) => (e.preventDefault(), run())}><Icon name={icon} /> <span>{label}</span></button>
  )
  return (
    <div className="type-bar" role="toolbar" aria-label={t('Schreiben')}>
      {button('cards', t('Karte'), card)}
      {button('plus', t('Einfügen'), () => type(`${space()}/`))}
      {button('undo', t('Rückgängig'), () => editor.chain().focus().undo().run(), !canUndo)}
    </div>
  )
}
