/** --kb: how much of the page the keyboard of a phone covers. Safari does not make the page smaller for it. */
const view = window.visualViewport
const measure = () => {
  if (!view || view.scale > 1.01) return // zoomed with two fingers
  const covered = Math.max(0, window.innerHeight - view.height - view.offsetTop)
  document.documentElement.style.setProperty('--kb', `${covered > 80 ? Math.round(covered) : 0}px`)
}
view?.addEventListener('resize', measure)
view?.addEventListener('scroll', measure)
