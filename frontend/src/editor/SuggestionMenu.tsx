import { Fragment, forwardRef, useEffect, useImperativeHandle, useState } from 'react'
import { createRoot, type Root } from 'react-dom/client'
import { t } from '../i18n'
import { isPhone } from '../useMedia'
import type { SuggestionKeyDownProps, SuggestionOptions, SuggestionProps } from '@tiptap/suggestion'

export interface MenuItem {
  title: string
  hint?: string
  icon?: string
  /** section header shown above the first item of each group */
  group?: string
  /** keyboard / Markdown shortcut, shown on the right */
  kbd?: string
}

interface MenuHandle {
  onKeyDown: (e: KeyboardEvent) => boolean
}

interface MenuProps {
  items: MenuItem[]
  command: (item: MenuItem) => void
  empty: string
}

const Menu = forwardRef<MenuHandle, MenuProps>(({ items, command, empty }, ref) => {
  const [index, setIndex] = useState(0)
  useEffect(() => setIndex(0), [items])

  useImperativeHandle(ref, () => ({
    onKeyDown: (e) => {
      if (e.key === 'ArrowDown') {
        setIndex((i) => (i + 1) % Math.max(items.length, 1))
        return true
      }
      if (e.key === 'ArrowUp') {
        setIndex((i) => (i - 1 + items.length) % Math.max(items.length, 1))
        return true
      }
      if (e.key === 'Enter' || e.key === 'Tab') {
        // nothing to pick ("see /etc/hosts" + Enter): let the key through
        if (!items[index]) return false
        command(items[index])
        return true
      }
      return false
    },
  }))

  // The cursor stays in the text; a screen reader is told there which entry is chosen.
  useEffect(() => {
    const text = document.activeElement
    if (!text?.classList.contains('ProseMirror')) return
    text.setAttribute('aria-controls', 'suggest-menu')
    if (items.length) text.setAttribute('aria-activedescendant', `suggest-${index}`)
    return () => ['aria-controls', 'aria-activedescendant'].forEach((a) => text.removeAttribute(a))
  }, [index, items])

  return (
    <div className="suggest-menu" id="suggest-menu" {...(items.length ? { role: 'listbox', 'aria-label': t('Vorschläge') } : { role: 'status' })}>
      {items.length === 0 && <div className="suggest-empty">{empty}</div>}
      {items.map((item, i) => (
        <Fragment key={item.title + i}>
          {item.group && item.group !== items[i - 1]?.group && <div className="suggest-group" role="presentation">{item.group}</div>}
          <button
            id={`suggest-${i}`}
            role="option"
            aria-selected={i === index}
            tabIndex={-1}
            className={i === index ? 'active' : ''}
            ref={i === index ? (el) => el?.scrollIntoView({ block: 'nearest' }) : undefined}
            onMouseEnter={() => setIndex(i)}
            onMouseDown={(e) => {
              e.preventDefault()
              command(item)
            }}
          >
            {item.icon && <span className="suggest-icon">{item.icon}</span>}
            <span className="suggest-title">
              {item.title}
              {item.hint && <span className="suggest-hint">{item.hint}</span>}
            </span>
            {item.kbd && <kbd>{item.kbd}</kbd>}
          </button>
        </Fragment>
      ))}
    </div>
  )
})

/** Suggestion `render` that shows a keyboard-navigable popup under the cursor. */
export function menuRenderer<I extends MenuItem>(empty: string): NonNullable<SuggestionOptions<I, I>['render']> {
  return () => {
    let el: HTMLDivElement | null = null
    let root: Root | null = null
    let handle: MenuHandle | null = null

    const draw = (props: SuggestionProps<I, I>) => {
      if (!el || !root) return
      const rect = props.clientRect?.()
      if (isPhone()) {
        // At the bottom, above the keyboard (see touch.css), and the line that is being written stays visible.
        el.classList.add('docked')
        const scroller = props.editor.view.dom.closest('.scroll')
        requestAnimationFrame(() => {
          const top = el?.getBoundingClientRect().top
          const line = props.clientRect?.()
          if (scroller && top && line && line.bottom + 10 > top) scroller.scrollTop += line.bottom + 10 - top
        })
      } else if (rect) {
        const below = rect.bottom + 6
        const room = window.innerHeight - below
        const tooLow = room < 368 && rect.top > room
        el.style.setProperty('--room', `${(tooLow ? rect.top : room) - 14}px`)
        el.style.left = `${Math.min(rect.left, window.innerWidth - 300)}px`
        el.style.top = tooLow ? '' : `${below}px`
        el.style.bottom = tooLow ? `${window.innerHeight - rect.top + 6}px` : ''
      }
      root.render(
        <Menu
          ref={(h) => {
            handle = h
          }}
          items={props.items}
          command={(item) => props.command(item as I)}
          empty={empty}
        />,
      )
    }

    return {
      onStart: (props) => {
        el = document.createElement('div')
        el.className = 'suggest-popup'
        document.body.appendChild(el)
        root = createRoot(el)
        draw(props)
      },
      onUpdate: draw,
      onKeyDown: ({ event }: SuggestionKeyDownProps) => {
        if (event.key === 'Escape') {
          el?.remove()
          return true
        }
        return handle?.onKeyDown(event) ?? false
      },
      onExit: () => {
        const r = root
        setTimeout(() => r?.unmount())
        el?.remove()
        el = null
        root = null
      },
    }
  }
}
