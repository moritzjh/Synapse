import { useLayoutEffect, useRef, useState } from 'react'
import { useMenu } from './menu'

export interface ContextItem {
  label: string
  run: () => void
  danger?: boolean
}

/** What can be done with something in the list, next to where it was clicked. */
export default function ContextMenu({ x, y, label, items, onClose }: { x: number; y: number; label: string; items: (ContextItem | false)[]; onClose: () => void }) {
  const box = useRef<HTMLDivElement>(null)
  const [at, setAt] = useState({ left: x, top: y })
  useMenu(box, onClose)
  // near the edge of the window it moves inside
  useLayoutEffect(() => {
    const { width, height } = box.current!.getBoundingClientRect()
    setAt({ left: Math.max(8, Math.min(x, window.innerWidth - width - 8)), top: Math.max(8, Math.min(y, window.innerHeight - height - 8)) })
  }, [x, y])
  return (
    <>
      <div className="more-scrim" onClick={onClose} />
      <div className="context-menu" role="menu" aria-label={label} ref={box} style={at} onClick={(e) => e.stopPropagation()}>
        {items.map((i) => i && (
          <button
            key={i.label} type="button" role="menuitem" className={i.danger ? 'danger' : undefined}
            onClick={() => {
              onClose()
              i.run()
            }}
          >
            {i.label}
          </button>
        ))}
      </div>
    </>
  )
}
