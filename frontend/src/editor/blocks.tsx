import { Node, mergeAttributes } from '@tiptap/core'
import { NodeViewContent, NodeViewWrapper, ReactNodeViewRenderer, type ReactNodeViewProps } from '@tiptap/react'
import { Icon } from '../components/Icons'
import { ConflictView } from '../sync/ConflictView'
import { titleOf, type NoteSummary } from '../api'
import { t } from '../i18n'

export interface PageLinkOptions {
  getNotes: () => NoteSummary[]
  onOpenNote: (id: number) => void
}

function PageLinkView({ node, extension, selected }: ReactNodeViewProps) {
  const opts = extension.options as PageLinkOptions
  const note = opts.getNotes().find((n) => n.id === node.attrs.noteId)
  return (
    <NodeViewWrapper
      className={`page-link ${selected ? 'selected' : ''} ${note ? '' : 'missing'}`}
      contentEditable={false}
      onClick={() => note && opts.onOpenNote(note.id)}
      data-drag-handle
    >
      <Icon name="note" />
      <span>{note ? titleOf(note.title) : node.attrs.title || t('Gelöschte Seite')}</span>
    </NodeViewWrapper>
  )
}

/** Notion-style subpage block: a link to a child note shown as its own row. */
export const PageLink = Node.create<PageLinkOptions>({
  name: 'pageLink',
  group: 'block',
  atom: true,
  draggable: true,
  addOptions() {
    return { getNotes: () => [], onOpenNote: () => {} }
  },
  addAttributes() {
    return { noteId: { default: null }, title: { default: '' }, noteUid: { default: null } } // noteUid: not arrived yet, see device sync
  },
  parseHTML() {
    return [{ tag: 'div[data-page-link]' }]
  },
  renderHTML({ HTMLAttributes }) {
    return ['div', mergeAttributes(HTMLAttributes, { 'data-page-link': '' })]
  },
  addNodeView() {
    return ReactNodeViewRenderer(PageLinkView)
  },
})

export const CALLOUTS = {
  note: { icon: '✎', label: t('Notiz') },
  tip: { icon: '✦', label: t('Tipp') },
  info: { icon: 'i', label: t('Info') },
  warning: { icon: '!', label: t('Achtung') },
  important: { icon: '★', label: t('Wichtig') },
} as const
type CalloutKind = keyof typeof CALLOUTS

function CalloutView(props: ReactNodeViewProps) {
  return props.node.attrs.kind === 'conflict' ? <ConflictView {...props} /> : <PlainCallout {...props} />
}

function PlainCallout({ node, updateAttributes, editor }: ReactNodeViewProps) {
  const isSummary = node.attrs.kind === 'summary' // written by brain/Distill, not one of the kinds to pick
  const kind = (node.attrs.kind in CALLOUTS ? node.attrs.kind : 'note') as CalloutKind
  const kinds = Object.keys(CALLOUTS) as CalloutKind[]
  return (
    <NodeViewWrapper className={`callout callout-${kind}`}>
      <button
        className="callout-icon"
        contentEditable={false}
        title={isSummary ? t('Kurzfassung') : t('{label} – klicken zum Wechseln', { label: CALLOUTS[kind].label })}
        onClick={() => !isSummary && editor.isEditable && updateAttributes({ kind: kinds[(kinds.indexOf(kind) + 1) % kinds.length] })}
      >
        {isSummary ? '≡' : CALLOUTS[kind].icon}
      </button>
      <NodeViewContent className="callout-body" />
    </NodeViewWrapper>
  )
}

/** Highlighted box (Notion callout, Obsidian "> [!tip]"). */
export const Callout = Node.create({
  name: 'callout',
  group: 'block',
  content: 'block+',
  defining: true,
  addAttributes() {
    return { kind: { default: 'note' } }
  },
  parseHTML() {
    return [{ tag: 'div[data-callout]', getAttrs: (el) => ({ kind: (el as HTMLElement).dataset.callout }) }]
  },
  renderHTML({ HTMLAttributes, node }) {
    return ['div', mergeAttributes(HTMLAttributes, { 'data-callout': node.attrs.kind }), 0]
  },
  addNodeView() {
    return ReactNodeViewRenderer(CalloutView)
  },
})
