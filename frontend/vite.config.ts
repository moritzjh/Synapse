import { createHash } from 'node:crypto'
import { readFileSync } from 'node:fs'
import { defineConfig, type Plugin } from 'vite'
import react from '@vitejs/plugin-react'

/** Writes sw.js with the files the app needs to start: the main script with what it imports, styles and the fonts of formulas. */
function worker(): Plugin {
  return {
    name: 'synapse-worker',
    apply: 'build',
    enforce: 'post',
    generateBundle(_, bundle) {
      const chunks = Object.values(bundle)
      const entry = chunks.find((c) => c.type === 'chunk' && c.isEntry)
      const page = bundle['index.html']
      if (entry?.type !== 'chunk' || page?.type !== 'asset') throw new Error('sw.js: the main script or the page is missing')
      const files = new Set<string>()
      const add = (name: string) => {
        const c = bundle[name]
        if (files.has(name) || c?.type !== 'chunk') return
        files.add(name)
        c.imports.forEach(add)
      }
      add(entry.fileName)
      // styles of parts that are loaded later are not in the page
      for (const c of chunks) if (String(page.source).includes(c.fileName) || c.fileName.endsWith('.woff2')) files.add(c.fileName)
      files.delete('index.html')
      const list = [...[...files].sort().map((f) => `/${f}`), '/manifest.webmanifest', '/manifest-share.webmanifest', '/icon-192.png', '/apple-touch-icon.png']
      const template = readFileSync(new URL('worker/sw.js', import.meta.url), 'utf8')
      const version = createHash('sha256').update(template + page.source + list.join()).digest('hex').slice(0, 16)
      const source = template.replace('__VERSION__', version).replace('__FILES__', JSON.stringify(list)).replace('__ENTRY__', `/${entry.fileName}`)
      this.emitFile({ type: 'asset', fileName: 'sw.js', source })
    },
  }
}

export default defineConfig({
  plugins: [react(), worker()],
  server: {
    proxy: { '/api': 'http://localhost:8080' },
  },
})
