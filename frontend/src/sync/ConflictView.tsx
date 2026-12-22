import { Fragment } from '@tiptap/pm/model'
import { NodeViewContent, NodeViewWrapper, type ReactNodeViewProps } from '@tiptap/react'
import { t } from '../i18n'

/** A block that was changed on two devices: the version of the other one, below the one from here. */
export function ConflictView({ node, editor, getPos }: ReactNodeViewProps) {
  const resolve = (how: 'other' | 'own' | 'both') => {
    const pos = getPos()
    if (pos === undefined) return
    const { state } = editor
    const before = state.doc.resolve(pos).nodeBefore
    const from = how === 'other' && before ? pos - before.nodeSize : pos
    const tr = state.tr.replaceWith(from, pos + node.nodeSize, how === 'own' ? Fragment.empty : node.content)
    editor.view.dispatch(tr.scrollIntoView())
    editor.commands.focus()
  }
  return (
    <NodeViewWrapper className="callout callout-conflict">
      <div className="conflict-head" contentEditable={false}>
        <b>{t('Auf zwei Geräten geändert')}</b>
        <span>{t('Darüber steht eine Fassung, hier die andere:')}</span>
      </div>
      <NodeViewContent className="callout-body" />
      {editor.isEditable && (
        <div className="conflict-actions" contentEditable={false}>
          <button className="btn small" onClick={() => resolve('own')}>{t('Obere behalten')}</button>
          <button className="btn small" onClick={() => resolve('other')}>{t('Diese nehmen')}</button>
          <button className="btn small ghost" onClick={() => resolve('both')}>{t('Beide behalten')}</button>
        </div>
      )}
    </NodeViewWrapper>
  )
}
