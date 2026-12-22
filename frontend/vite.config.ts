import { createHash } from 'node:crypto'
import { readFileSync } from 'node:fs'
import { gzipSync } from 'node:zlib'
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
      // loaded later, but learning and reading have to work without a connection
      for (const part of ['src/components/Review.tsx', 'src/editor/RichEditor.tsx']) {
        const chunk = chunks.find((c) => c.type === 'chunk' && c.moduleIds.some((id) => id.endsWith(part)))
        if (!chunk) throw new Error(`sw.js: ${part} is missing`)
        add(chunk.fileName)
      }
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

/** Compressed copies of the large files; the server sends them to browsers that understand them. */
function compressed(): Plugin {
  return {
    name: 'synapse-compressed',
    apply: 'build',
    enforce: 'post',
    generateBundle: {
      order: 'post',
      handler(_, bundle) {
        for (const c of Object.values(bundle)) {
          if (!/^assets\/[\w.-]+\.(m?js|css|wasm)$/.test(c.fileName)) continue
          const data = c.type === 'chunk' ? Buffer.from(c.code) : Buffer.from(c.source)
          if (data.length > 8_000) this.emitFile({ type: 'asset', fileName: `${c.fileName}.gz`, source: gzipSync(data, { level: 9 }) })
        }
      },
    },
  }
}

export default defineConfig({
  plugins: [react(), worker(), compressed()],
  server: {
    proxy: { '/api': 'http://localhost:8080' },
  },
})
