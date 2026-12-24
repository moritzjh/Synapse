// Measures the app in a browser: node scripts/speed/app.mjs <binary> <notes> [desktop|phone] [port]
// phone = 390x844, processor 4 times slower, 1.6 Mbit/s with 150 ms delay. Needs Playwright.
import { spawn, execFileSync } from 'node:child_process'
import { mkdtempSync, rmSync } from 'node:fs'
import { createRequire } from 'node:module'
import { tmpdir } from 'node:os'
import { join } from 'node:path'

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT ?? 'playwright')
const [bin, notes, device = 'desktop', port = '9521'] = process.argv.slice(2)
const phone = device === 'phone'
// not "localhost": from another device the app keeps copies and answers are compressed
const host = phone ? 'synapse.test' : '127.0.0.1'
const B = `http://${host}:${port}`, local = `http://127.0.0.1:${port}`
const root = join(import.meta.dirname, '../..')
const dir = mkdtempSync(join(tmpdir(), 'speed-'))
execFileSync(process.execPath, [join(import.meta.dirname, 'vault.mjs'), join(dir, 'v'), notes])
const sleep = (ms) => new Promise((ok) => setTimeout(ok, ms))
const row = (name, ...v) => console.log(name.padEnd(34), v.join('  '))
const server = spawn(bin, [], { stdio: 'ignore', env: { ...process.env, PORT: port, SYNAPSE_VAULT: join(dir, 'v'), SYNAPSE_DB: join(dir, 'n.db'), SYNAPSE_CONFIG_DIR: join(dir, 'c'), SYNAPSE_MODEL: '', SYNAPSE_ALLOWED_HOSTS: 'synapse.test', SYNAPSE_STATIC: join(root, 'frontend/dist') } })
const browser = await chromium.launch({ args: ['--host-resolver-rules=MAP synapse.test 127.0.0.1', '--js-flags=--expose-gc'] })
try {
  while (!(await fetch(`${local}/api/status`).then((r) => r.ok, () => false))) await sleep(50)
  const list = (await (await fetch(`${local}/api/tree`)).json()).notes
  await fetch(`${local}/api/exams`, { method: 'POST', body: JSON.stringify({ name: 'Klausur', date: new Date(Date.now() + 9 * 864e5).toISOString().slice(0, 10), note_ids: list.filter((_, i) => i % 8 === 0).map((n) => n.id) }) })

  const context = await browser.newContext(phone ? { viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true } : { viewport: { width: 1400, height: 900 } })
  await context.addInitScript(() => localStorage.setItem('synapse.lang', 'de'))
  const page = await context.newPage()
  page.on('pageerror', (e) => row('PAGE ERROR', e.message))
  const cdp = await context.newCDPSession(page)
  await cdp.send('Network.enable')
  await cdp.send('Performance.enable')
  if (phone) {
    await cdp.send('Emulation.setCPUThrottlingRate', { rate: 4 })
    await cdp.send('Network.emulateNetworkConditions', { offline: false, latency: 150, downloadThroughput: 200_000, uploadThroughput: 94_000 })
  }
  let bytes = 0, requests = 0
  cdp.on('Network.loadingFinished', (e) => ((bytes += e.encodedDataLength), requests++))
  const metrics = async () => Object.fromEntries((await cdp.send('Performance.getMetrics')).metrics.map((m) => [m.name, m.value]))
  const timed = async (name, run) => {
    const a = performance.now(), t = (await metrics()).TaskDuration
    await run()
    const ms = Math.round(performance.now() - a), busy = Math.round(((await metrics()).TaskDuration - t) * 1000)
    row(name, `${ms} ms`, busy < 0 ? '' : `main thread ${busy} ms`) // starts anew with another page
  }
  const load = async (name) => {
    bytes = requests = 0
    await timed(name, async () => {
      await page.goto(B, { waitUntil: 'commit' })
      await page.waitForSelector('.home-notes button', { timeout: 60_000 })
    })
    row('  until then', `${Math.round(bytes / 1024)} KB`, `${requests} requests`)
  }
  await load('first page, nothing cached')
  await sleep(phone ? 25_000 : 8000)
  row('  with what is fetched afterwards', `${Math.round(bytes / 1024)} KB`, `${requests} requests`)
  await load('first page, again')
  await sleep(6000)

  const idle = async (name, s) => {
    bytes = requests = 0
    const t = (await metrics()).TaskDuration
    await sleep(s * 1000)
    row(name, `${(requests / s * 60).toFixed(0)} requests/min`, `${Math.round(bytes / s * 60 / 1024)} KB/min`, `main thread ${Math.round(((await metrics()).TaskDuration - t) / s * 60000)} ms/min`)
  }
  await idle('idle, start page', 20)
  const hide = (h) => page.evaluate((h) => {
    Object.defineProperty(document, 'hidden', { configurable: true, get: () => h })
    Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => (h ? 'hidden' : 'visible') })
    document.dispatchEvent(new Event('visibilitychange'))
  }, h)
  await hide(true)
  await idle('idle, hidden', 15)
  await hide(false)

  await timed('open a note', async () => {
    await page.locator('.home-notes button').nth(1).click()
    await page.waitForSelector('.ProseMirror')
  })
  await sleep(1500)
  await idle('idle, in a note', 15)

  // Ctrl+K as in the app, also on the phone
  await timed('Ctrl+K', async () => {
    await page.keyboard.press('Control+k')
    await page.waitForSelector('[role=dialog] input, .palette input')
  })
  await timed('Ctrl+K, type "lang"', async () => {
    await page.keyboard.type('Lang', { delay: 40 })
    await page.waitForFunction(() => /Lang/.test(document.querySelector('.palette [aria-selected=true], [role=option]')?.textContent ?? ''))
  })
  await timed('open the long note (600 blocks)', async () => {
    await page.keyboard.press('Enter')
    await page.waitForFunction(() => document.querySelectorAll('.ProseMirror > *').length > 550)
  })
  await sleep(2500)
  await page.evaluate(() => {
    window.keys = []
    new PerformanceObserver((l) => l.getEntries().forEach((e) => e.name === 'keydown' && window.keys.push(e.duration))).observe({ type: 'event', durationThreshold: 16 })
    const p = document.querySelectorAll('.ProseMirror > p')[200]
    p.scrollIntoView({ block: 'center' })
    getSelection().collapse(p.firstChild, 3)
    document.querySelector('.ProseMirror').focus()
  })
  await sleep(500)
  const t = (await metrics()).TaskDuration
  await page.keyboard.type('Mitochondrien sind sehr gut und immer da ', { delay: 90 })
  await sleep(300)
  const keys = await page.evaluate(() => window.keys.sort((a, b) => a - b))
  row('typing in it, 41 keys', `main thread ${(((await metrics()).TaskDuration - t) * 1000 / 41).toFixed(1)} ms/key`, `median ${keys[keys.length >> 1] ?? '<16'} ms, slowest ${keys.at(-1)} ms, ${keys.length} above 16 ms`)
  await timed('saving it', () => page.waitForResponse((r) => r.request().method() === 'PUT').then(() => sleep(1000)))

  await page.goto(B)
  await page.waitForSelector('.home-notes button')
  await sleep(4000)
  const measure = async () => {
    await cdp.send('HeapProfiler.collectGarbage')
    const m = await metrics()
    return `${(m.JSHeapUsedSize / 1e6).toFixed(1)} MB  ${m.Nodes} nodes  ${m.JSEventListeners} listeners`
  }
  const go = async (n) => {
    for (let i = 0; i < n; i++) {
      await page.keyboard.press('Control+k')
      await page.waitForSelector('[role=dialog] input, .palette input')
      await page.keyboard.type(String(10 + i % 80))
      await sleep(60)
      await page.keyboard.press('Enter')
      await page.waitForSelector('.ProseMirror')
      await sleep(120)
    }
  }
  if (!phone) {
    await go(10)
    row('memory after 10 notes', await measure())
    await go(60)
    row('memory after 70 notes', await measure())
  }
  await page.goto(B)
  await page.waitForSelector('.home-notes button')
  await sleep(3000)
  const command = async (words) => {
    await page.keyboard.press('Control+k')
    await page.waitForSelector('[role=dialog] input, .palette input')
    await page.keyboard.type(words)
    await sleep(100)
    await page.keyboard.press('Enter')
  }
  await timed('start learning', async () => {
    await command('Lernen')
    await page.waitForSelector('.reveal-btn', { timeout: 60_000 })
  })
  await timed('graph', async () => {
    await command('Graph')
    await page.waitForSelector('canvas', { timeout: 60_000 })
    await sleep(3000)
  })
  await idle('idle, graph', 15)
} finally {
  await browser.close()
  server.kill()
  await new Promise((ok) => server.on('exit', ok))
  rmSync(dir, { recursive: true, force: true })
}
