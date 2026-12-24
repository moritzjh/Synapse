import { isTouch } from './useMedia'

/**
 * --kb: how much of the page the keyboard on the screen covers. Safari does not make the page smaller for it.
 * Others do; <html data-kb> says in both cases that the keyboard is there.
 */
const view = window.visualViewport
const tallest = new Map<number, number>() // the height without a keyboard, for each width
const measure = () => {
  if (!view || view.scale > 1.01) return // zoomed with two fingers
  const covered = Math.max(0, window.innerHeight - view.height - view.offsetTop)
  const full = Math.max(tallest.get(window.innerWidth) ?? 0, window.innerHeight)
  tallest.set(window.innerWidth, full)
  document.documentElement.toggleAttribute('data-kb', isTouch() && (covered > 80 || full - window.innerHeight > 120))
  document.documentElement.style.setProperty('--kb', `${covered > 80 ? Math.round(covered) : 0}px`)
}
view?.addEventListener('resize', measure)
measure()
view?.addEventListener('scroll', measure)
