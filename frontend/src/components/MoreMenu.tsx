import { useEffect, useRef, useState } from 'react'
import { Icon, type IconName } from './Icons'
import { useBack } from '../back'
import { t } from '../i18n'

export interface MoreItem {
  icon: IconName
  label: string
  run: () => void
  /** longer explanation */
  title?: string
  danger?: boolean
  on?: boolean
}

/** "⋯": everything that is not needed all the time. On a phone it opens from the bottom. */
export default function MoreMenu({ items, label = t('Mehr') }: { items: (MoreItem | false | null | undefined)[]; label?: string }) {
  const [open, setOpen] = useState(false)
  const box = useRef<HTMLDivElement>(null)
  useBack(() => setOpen(false), open)
  useEffect(() => {
    if (!open) return
    const key = (e: KeyboardEvent) => {
      if (e.key === 'Escape') setOpen(false)
      if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return
      e.preventDefault()
      const all = [...(box.current?.querySelectorAll<HTMLElement>('[role=menuitem]') ?? [])]
      const i = all.indexOf(document.activeElement as HTMLElement)
      all[(i + (e.key === 'ArrowDown' ? 1 : i < 0 ? 0 : -1) + all.length) % all.length]?.focus()
    }
    const out = (e: PointerEvent) => !box.current?.contains(e.target as Node) && setOpen(false)
    document.addEventListener('keydown', key)
    document.addEventListener('pointerdown', out)
    return () => {
      document.removeEventListener('keydown', key)
      document.removeEventListener('pointerdown', out)
    }
  }, [open])
  return (
    <div className="more" ref={box}>
      <button type="button" className={`icon-btn ${open ? 'on' : ''}`} title={label} aria-label={label} aria-haspopup="menu" aria-expanded={open} onClick={() => setOpen(!open)}>
        <Icon name="more" />
      </button>
      {open && <div className="more-scrim" onClick={() => setOpen(false)} />}
      {open && (
        <div className="more-menu" role="menu" aria-label={label}>
          {items.map((i) => i && (
            <button
              key={i.label} type="button" role="menuitem" title={i.title} className={`${i.danger ? 'danger' : ''} ${i.on ? 'on' : ''}`}
              onClick={() => {
                setOpen(false)
                i.run()
              }}
            >
              <Icon name={i.icon} /> {i.label}
            </button>
          ))}
        </div>
      )}
    </div>
  )
}
