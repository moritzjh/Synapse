/** Tab stays inside of the dialog on top, also when the focus was still on the page behind it. */
const FOCUSABLE = 'button:not(:disabled), a[href], input:not(:disabled), textarea:not(:disabled), select:not(:disabled), summary, [contenteditable=true], [tabindex="0"]'
// a closed <details> has boxes, too
const visible = (x: HTMLElement) => (x.checkVisibility ? x.checkVisibility() : x.getClientRects().length > 0)
window.addEventListener('keydown', (e) => {
  if (e.key !== 'Tab' || e.defaultPrevented) return
  const box = [...document.querySelectorAll<HTMLElement>('[aria-modal=true]')].filter((d) => d.getClientRects().length).pop()
  if (!box) return
  const all = [...box.querySelectorAll<HTMLElement>(FOCUSABLE)].filter((x) => x.tabIndex >= 0 && visible(x))
  if (!all.length) return e.preventDefault()
  const now = document.activeElement
  const edge = e.shiftKey ? all[0] : all[all.length - 1]
  if (now !== edge && now !== box && box.contains(now)) return
  if (now === box && !e.shiftKey) return
  e.preventDefault()
  ;(e.shiftKey ? all[all.length - 1] : all[0]).focus()
})

// Tabs: the arrow keys go through them, as their role promises.
window.addEventListener('keydown', (e) => {
  const tab = (e.target as HTMLElement).closest?.('[role=tab]')
  if (!tab || (e.key !== 'ArrowRight' && e.key !== 'ArrowLeft')) return
  const all = [...(tab.parentElement?.querySelectorAll<HTMLElement>('[role=tab]') ?? [])]
  const next = all[(all.indexOf(tab as HTMLElement) + (e.key === 'ArrowRight' ? 1 : -1) + all.length) % all.length]
  e.preventDefault()
  next?.focus()
  next?.click()
})
