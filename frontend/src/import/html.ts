/** Anki field HTML → text with "\n" line breaks, MathJax as $…$, and the images it shows. */
export function fieldToText(html: string): { text: string; images: string[] } {
  const images: string[] = []
  const doc = new DOMParser().parseFromString(`<body>${html}</body>`, 'text/html')
  let text = ''
  const walk = (n: Node) => {
    if (n.nodeType === Node.TEXT_NODE) {
      text += n.textContent ?? ''
      return
    }
    if (!(n instanceof HTMLElement)) return
    const tag = n.tagName
    if (tag === 'BR') return void (text += '\n')
    if (tag === 'IMG') {
      const src = n.getAttribute('src')
      if (src) {
        let name = src
        try {
          name = decodeURIComponent(src)
        } catch {
          /* a literal "%" in the file name */
        }
        images.push(name)
      }
      return
    }
    if (tag === 'SCRIPT' || tag === 'STYLE') return
    const block = /^(DIV|P|LI|UL|OL|H[1-6]|TR|TABLE|BLOCKQUOTE|PRE)$/.test(tag)
    if (block && text && !text.endsWith('\n')) text += '\n'
    if (tag === 'LI') text += '• '
    n.childNodes.forEach(walk)
    if (block && !text.endsWith('\n')) text += '\n'
  }
  doc.body.childNodes.forEach(walk)
  text = text
    .replace(/\[sound:[^\]]*\]/g, '')
    .replace(/\u00a0/g, ' ')
    // MathJax → $…$ (marked with private-use chars so literal dollars stay text)
    .replace(/\\\((.+?)\\\)/gs, (_, m) => `\uE000${m.trim()}\uE001`)
    .replace(/\\\[(.+?)\\\]/gs, (_, m) => `\uE000${m.trim()}\uE001`)
    .replace(/[ \t]+\n/g, '\n')
    .replace(/\n{3,}/g, '\n\n')
    .trim()
  return { text, images }
}
