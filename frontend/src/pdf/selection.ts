/**
 * Keeps a text selection from jumping to the end of the page while the pointer is between two lines.
 * The text of a PDF page is made of single pieces with nothing in between; an invisible area that
 * always sits right behind the selected text catches the pointer there. Same approach as the viewer
 * of pdf.js (TextLayerBuilder, Apache-2.0).
 */
const layers = new Map<HTMLElement, HTMLElement>()
let stop: AbortController | null = null

function reset(layer: HTMLElement, end: HTMLElement) {
  layer.append(end)
  end.style.userSelect = ''
  layer.classList.remove('selecting')
}
const resetAll = () => layers.forEach((end, layer) => reset(layer, end))

function listen() {
  stop = new AbortController()
  const { signal } = stop
  let down = false
  let before: Range | null = null
  document.addEventListener('pointerdown', () => (down = true), { signal })
  document.addEventListener('pointerup', () => ((down = false), resetAll()), { signal })
  document.addEventListener('pointercancel', () => ((down = false), resetAll()), { signal })
  window.addEventListener('blur', () => ((down = false), resetAll()), { signal })
  document.addEventListener(
    'selectionchange',
    () => {
      const selection = document.getSelection()
      if (!selection?.rangeCount || !down) return resetAll()
      const range = selection.getRangeAt(0)
      layers.forEach((end, layer) => (range.intersectsNode(layer) ? layer.classList.add('selecting') : reset(layer, end)))
      const startMoved = !!before && (range.compareBoundaryPoints(Range.END_TO_END, before) === 0 || range.compareBoundaryPoints(Range.START_TO_END, before) === 0)
      before = range.cloneRange()
      let at: Node | null = startMoved ? range.startContainer : range.endContainer
      if (at.nodeType === Node.TEXT_NODE) at = at.parentNode
      if (!startMoved && range.endOffset === 0) {
        do {
          while (at && !at.previousSibling) at = at.parentNode
          at = at?.previousSibling ?? null
        } while (at && !at.childNodes.length)
      }
      const layer = at?.parentElement?.closest<HTMLElement>('.pdf-text')
      const end = layer && layers.get(layer)
      if (!at || !end || at === end) return
      end.style.userSelect = 'text'
      at.parentNode!.insertBefore(end, startMoved ? at : at.nextSibling)
    },
    { signal },
  )
}

/** Call once per text layer, after its text is in place. Returns the clean-up. */
export function steadySelection(layer: HTMLElement): () => void {
  const end = document.createElement('div')
  end.className = 'pdf-text-end'
  layer.append(end)
  layers.set(layer, end)
  if (!stop) listen()
  return () => {
    layers.delete(layer)
    if (!layers.size) {
      stop?.abort()
      stop = null
    }
  }
}
