/*
 * Keeps the app itself (not the notes) on this device, so that it opens without a connection.
 *
 * vite.config.ts fills in the files of this build and their version. They are fetched together when a new version
 * is installed; a version that is not complete is never used. Online the page always comes from Synapse, so an update
 * shows after the next reload, and since the names of all files contain a hash of their content, a page only ever
 * gets the files it was built with.
 *
 * Everything else passes by without being touched: /api, /mcp, /uploads, /p (shared pages) and other websites.
 */
const VERSION = '__VERSION__'
const FILES = __FILES__
const ENTRY = '__ENTRY__'
const CACHE = `synapse-${VERSION}`
const PATIENCE_MS = 4000

self.addEventListener('install', (event) => {
  event.waitUntil(
    (async () => {
      const cache = await caches.open(CACHE)
      try {
        const page = await fetch('/', { cache: 'no-store' })
        // Synapse was updated once more in between: this page belongs to other files
        if (!page.ok || !(await page.clone().text()).includes(ENTRY)) throw new Error('not the page of this version')
        await cache.addAll(FILES)
        await cache.put('/', page)
      } catch (e) {
        await caches.delete(CACHE)
        throw e
      }
      await self.skipWaiting()
    })(),
  )
})

self.addEventListener('activate', (event) => {
  event.waitUntil(
    (async () => {
      for (const name of await caches.keys()) if (name.startsWith('synapse-') && name !== CACHE) await caches.delete(name)
      await self.clients.claim()
    })(),
  )
})

const kept = async (path) => (await caches.open(CACHE)).match(path)

/** The page from Synapse; the kept one if there is no answer, or only one from a proxy in front of it. */
async function page(request) {
  const own = await kept('/')
  if (!own) return fetch(request)
  const answer = fetch(request).then((r) => (r.status >= 500 ? own.clone() : r), () => own.clone())
  return Promise.race([answer, new Promise((resolve) => setTimeout(() => resolve(own.clone()), PATIENCE_MS))])
}

self.addEventListener('fetch', (event) => {
  const { request } = event
  if (request.method !== 'GET') return
  const url = new URL(request.url)
  if (url.origin !== self.location.origin) return
  if (request.mode === 'navigate') {
    if (url.pathname === '/' || url.pathname === '/index.html') event.respondWith(page(request))
    return
  }
  if (FILES.includes(url.pathname) && !url.search) event.respondWith(kept(url.pathname).then((r) => r ?? fetch(request)))
})
