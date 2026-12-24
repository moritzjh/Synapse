// Makes all pictures of README.md and the website again, from the demo vault:
//
//   node scripts/screenshots/run.mjs            the still pictures (docs/screenshots/*.png)
//   node scripts/screenshots/run.mjs note study only these
//   node scripts/screenshots/run.mjs --gifs     demo.gif and ai-demo.gif, needs ffmpeg
//
// Needs the built backend and frontend, an embedding model and Playwright, like scripts/security-check.
// SYNAPSE_MODEL, PORT, SYNAPSE_BIN and OUT (another folder for the result) can be set.
// The AI is a small server in this file that answers with fixed texts: no key, nothing leaves the computer.
import { execFileSync, spawn } from 'node:child_process'
import { cpSync, existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs'
import { createServer } from 'node:http'
import { createRequire } from 'node:module'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

const root = resolve(dirname(fileURLToPath(import.meta.url)), '../..')
const require = createRequire(join(root, 'frontend/package.json'))
const load = (name) => {
  try {
    return require(name)
  } catch {
    return undefined
  }
}
const playwright = load('playwright-core') ?? load('playwright')
if (!playwright) throw new Error('Playwright not found: npm install --no-save playwright-core (in frontend/)')

const port = Number(process.env.PORT ?? 9450)
const base = `http://127.0.0.1:${port}`
const out = resolve(process.env.OUT ?? join(root, 'docs/screenshots'))
const args = process.argv.slice(2)
const gifs = args.includes('--gifs')
const only = args.filter((a) => !a.startsWith('--'))
const dir = mkdtempSync(join(tmpdir(), 'synapse-pictures-'))
const DAY = 86_400_000
const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

// ---- the invented AI ----------------------------------------------------------------------

const ANSWERS = [
  ['You fill in the answer side', 'Two – a smooth outer membrane and a folded inner membrane (the cristae).'],
  [
    'A student is studying a flashcard',
    'The citric acid cycle needs enzymes and carriers that float in the **matrix**, the space enclosed by the inner membrane. That is no accident: the NADH it makes is handed straight to the electron transport chain in the inner membrane right next to it, so the steps of [[Cellular Respiration]] work like stations on an assembly line.\n\nThink of the matrix as the furnace room and the inner membrane as the generator wall around it.\n\n*Cycle in the centre, chain on the wall.*',
  ],
  [
    'Create flashcards',
    '<edit><find></find><replace>## Flashcards\n\nWhat do mitochondria produce for the cell? >> Most of its ATP\n\nWhat is the folded inner membrane called? >> Cristae\n\nFrom whom is mitochondrial DNA inherited? >> Only from the mother\n\nWhich theory explains why mitochondria have their own DNA? >> The endosymbiont theory</replace></edit>\n\nI added four cards under **Flashcards** at the end of the note. The citric acid cycle already had one.',
  ],
  [
    '',
    'Mitochondria were once free-living bacteria that were swallowed by an ancestor of our cells: the **endosymbiont theory**. They kept a small ring of their own DNA, apart from the DNA in the nucleus.\n\nWhy only from the mother? An egg cell brings along a great many mitochondria. The few in the sperm cell are broken down after fertilization, so yours are copies of your mother\'s.\n\nThat is why researchers use this DNA to trace maternal lines back over generations.',
  ],
]

const ai = createServer(async (req, res) => {
  let asked = ''
  for await (const chunk of req) asked += chunk
  const { messages = [] } = JSON.parse(asked || '{}')
  const system = messages[0].content
  const answer = ANSWERS.find(([key]) => messages.at(-1).content.includes(key) || (!system.includes('side panel') && system.includes(key)))[1]
  res.writeHead(200, { 'Content-Type': 'text/event-stream' })
  if (gifs) await sleep(500)
  for (const part of answer.match(/\s*\S+/g)) {
    res.write(`data: ${JSON.stringify({ choices: [{ delta: { content: part } }] })}\n\n`)
    if (gifs) await sleep(32)
  }
  res.end('data: [DONE]\n\n')
})

// ---- Synapse with the demo vault ----------------------------------------------------------

// similar questions with different answers for the mix-up training
const EXTRA = {
  'Biology/Human Body': '# Human Body\n\nThe heart pumps blood through two circuits.\n\nArteries carry blood >> away from the heart\n\nVeins carry blood >> towards the heart\n\nThe systole is the phase in which the heart >> contracts and pushes blood out\n\nThe diastole is the phase in which the heart >> relaxes and fills with blood\n\nSee also [[Cell]] and [[Cellular Respiration]].',
  'Computer Science/Networking': '# Networking\n\nTCP is a protocol that >> checks that all packets arrive, in order\n\nUDP is a protocol that >> sends packets without checking whether they arrive\n\nFinding the shortest route is a job for [[Algorithms]].',
}
// how long ago each note was studied and how firmly it sits (stability in days); the others are new
const LEARNED = { Welcome: [1, 60], 'French Revolution': [2, 40], Photosynthesis: [1, 25], "Newton's Laws": [18, 8], Relativity: [40, 5], Energy: [3, 30], Cell: [2, 45], Nucleus: [16, 9], Algorithms: [30, 6] }

let children = []

async function api(path, body, method = body ? 'POST' : 'GET') {
  const res = await fetch(base + path, { method, headers: { 'Content-Type': 'application/json' }, body: body && JSON.stringify(body) })
  if (!res.ok) throw new Error(`${method} ${path}: ${res.status} ${await res.text()}`)
  return res.status === 204 ? undefined : res.json()
}

/** A fresh Synapse in its own folder; `learned`: with a learning history and an exam. */
async function start({ extra = false, learned = false, withAi = false } = {}) {
  const home = mkdtempSync(join(dir, 'run-'))
  const vault = join(home, 'Notes')
  cpSync(join(root, 'demo/vault'), vault, { recursive: true })
  const bin = resolve(process.env.SYNAPSE_BIN ?? join(root, 'backend/build/synapse'))
  const model = resolve(process.env.SYNAPSE_MODEL ?? ['', '-q8'].map((q) => join(root, `models/multilingual-e5-small${q}`)).find((m) => existsSync(m)) ?? '')
  const child = spawn(bin, [], {
    stdio: 'ignore',
    env: { ...process.env, PORT: String(port), SYNAPSE_LAN_PORT: String(port + 1), SYNAPSE_STATIC: join(root, 'frontend/dist'), SYNAPSE_VAULT: vault, SYNAPSE_CONFIG_DIR: join(home, 'config'), SYNAPSE_MODEL: model },
  })
  children.push(child)
  for (let i = 0; ; i++) {
    if (child.exitCode !== null) throw new Error(`Synapse stopped at once (is port ${port} free?)`)
    try {
      if ((await api('/api/tree')).notes.length) break
    } catch {
      if (i > 100) throw new Error('Synapse does not answer')
    }
    await sleep(100)
  }
  if (extra) for (const [path, markdown] of Object.entries(EXTRA)) await api('/api/notes', { title: path.split('/')[1], folder: path.split('/')[0], markdown })
  const { notes } = await api('/api/tree')
  const id = Object.fromEntries(notes.map((n) => [n.path.split('/').pop().replace(/\.md$/, ''), n.id]))
  if (learned) {
    const cards = []
    for (const [title, [ago, stability]] of Object.entries(LEARNED))
      for (const c of await api(`/api/notes/${id[title]}/cards`)) {
        const last = Date.now() - ago * DAY
        cards.push({ id: c.id, state: 2, stability, difficulty: 5, last_review: last, due: last + stability * DAY, reps: 4, lapses: 0 })
      }
    await api('/api/cards/progress', { cards })
    const date = new Date(Date.now() + 60 * DAY).toISOString().slice(0, 10)
    await api('/api/exams', { name: 'Biology midterm', date, note_ids: notes.filter((n) => n.path.startsWith('Biology')).map((n) => n.id) })
  }
  if (withAi) await api('/api/settings', { ai: { provider: 'custom', base_url: `http://localhost:${port + 2}/v1`, model: 'demo' } }, 'PUT')
  if (!(await api('/api/status')).semantic.enabled) throw new Error('no embedding model: run scripts/download_model.sh e5q, or set SYNAPSE_MODEL')
  for (let i = 0; i < 300; i++) {
    if (!(await api('/api/status')).semantic.pending) break
    await sleep(100)
  }
  await sleep(1500)
  return {
    id,
    stop: () => new Promise((r) => (child.once('exit', r), child.kill())),
  }
}

// ---- the pictures ---------------------------------------------------------------------------

let browser
async function open({ phone = false, dark = false, width = 1440, height = 900, ...more } = {}) {
  const size = phone ? { viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true, deviceScaleFactor: 2 } : { viewport: { width, height } }
  const context = await browser.newContext({ ...size, locale: 'en-US', colorScheme: dark ? 'dark' : 'light', ...more })
  await context.addInitScript(() => {
    localStorage.setItem('synapse.lang', 'en')
    if (!localStorage.getItem('synapse.expanded')) localStorage.setItem('synapse.expanded', JSON.stringify(['Biology', 'Biology/Cell']))
  })
  const page = await context.newPage()
  page.setDefaultTimeout(10_000)
  page.on('pageerror', (e) => console.log('error in the page:', e.message))
  await page.goto(base)
  await page.locator('.home h1').waitFor()
  return page
}

const button = (page, name) => page.getByRole('button', { name, exact: true }).first()
const nav = (page, name) => page.locator('.sidebar .nav-item', { hasText: name }).first().click()

async function note(page, title) {
  await page.keyboard.press('Control+k')
  await page.keyboard.type(title, { delay: 15 })
  await page.locator('[role=option]', { hasText: title }).first().waitFor()
  await sleep(300)
  await page.keyboard.press('Enter')
  await page.locator('.title-input').first().waitFor()
  await page.locator('.ProseMirror').first().waitFor()
}

async function more(page, name) {
  await page.locator('.note-top').getByRole('button', { name: 'More' }).click()
  await page.getByRole('menuitem', { name }).click()
}

async function graph(page, view) {
  await nav(page, 'Graph')
  await page.locator('.graph canvas').waitFor()
  if (view) await page.getByRole('tab', { name: view }).click()
  await sleep(4000) // until the map has settled
  await wholeGraph(page)
}

async function wholeGraph(page) {
  await page.locator('.graph-actions').getByRole('button', { name: 'Fit all' }).click()
  await sleep(700)
  await page.mouse.move(850, 420)
  await page.mouse.wheel(0, -120)
  await page.mouse.move(700, 890)
  await sleep(800)
}

/** Marks a text in the note like with the mouse. */
async function select(page, text) {
  const box = await page.locator('.ProseMirror p', { hasText: text }).first().boundingBox()
  await page.mouse.move(box.x + 2, box.y + box.height / 2)
  await page.mouse.click(box.x + 60, box.y + box.height / 2, { clickCount: 3 })
  await page.locator('.bubble').waitFor()
}

const QUESTION = 'How many membranes do mitochondria have? >> '
async function addLine(page, text, delay = 0) {
  await page.locator('.ProseMirror > p').last().click()
  await sleep(200)
  await page.keyboard.press('End')
  await sleep(200)
  await page.keyboard.press('Enter')
  await page.keyboard.type(text, { delay })
}

const DNA = 'Mitochondria have their own DNA'

// each group gets its own Synapse, so no picture depends on another
const groups = [
  {
    start: {},
    pictures: {
      note: async (shot) => {
        const page = await open()
        await note(page, 'Cellular Respiration')
        await shot(page)
      },
      latex: async (shot) => {
        const page = await open()
        await note(page, 'Relativity')
        await shot(page)
      },
      dark: async (shot) => {
        const page = await open({ dark: true })
        await note(page, 'Cell')
        await shot(page)
      },
      folder: async (shot) => {
        const page = await open()
        await page.locator('.sidebar .tree-row, .sidebar [role=treeitem]', { hasText: 'Biology' }).first().click()
        await shot(page)
      },
      graph: async (shot) => {
        const page = await open()
        await graph(page)
        await shot(page)
      },
      'graph-dark': async (shot) => {
        const page = await open({ dark: true })
        await graph(page)
        await shot(page)
      },
      explain: async (shot) => {
        const page = await open()
        await note(page, 'Relativity')
        await more(page, 'Explain')
        await page.locator('.explain-input').fill('Special relativity says that mass and energy are the same thing, E = mc². Albert Einstein published it in 1905.')
        await page.locator('.explain-actions .btn.primary').click()
        await page.locator('.explain-list').waitFor()
        await shot(page)
      },
      study: async (shot) => {
        const page = await open()
        await note(page, 'French Revolution')
        await page.locator('.note-top').getByRole('button', { name: 'Study' }).click()
        await until(page, '.fc.kind-list', 'Key phases')
        await page.keyboard.press('Space')
        await page.keyboard.press('Space')
        await shot(page)
      },
    },
  },
  {
    start: { extra: true, learned: true },
    pictures: {
      knowledge: async (shot) => {
        const page = await open()
        await graph(page, 'Knowledge')
        await shot(page)
      },
      timetravel: async (shot) => {
        const page = await open()
        await graph(page, 'Knowledge')
        await page.locator('.graph-time input[type=range]').evaluate((el) => {
          Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(el, 90)
          el.dispatchEvent(new Event('input', { bubbles: true }))
        })
        await sleep(1500)
        await wholeGraph(page)
        await shot(page)
      },
      mixups: async (shot) => {
        const page = await open()
        await nav(page, 'Study')
        await page.locator('.study-mode, .link-btn', { hasText: /mix-ups|similar cards/i }).first().click()
        for (let i = 0; !(await page.locator('.cf-q', { hasText: 'Arteries' }).count()); i++) {
          if (i > 10) throw new Error('arteries and veins are not among the pairs')
          await page.keyboard.press('Space')
          await page.keyboard.press('2')
          await sleep(500)
        }
        await page.keyboard.press('Space')
        await shot(page)
      },
      'phone-home': async (shot) => shot(await open({ phone: true })),
      'phone-note': async (shot) => {
        const page = await open({ phone: true })
        await page.locator('.tab-bar button', { hasText: 'Notes' }).click()
        await page.locator('.sidebar').getByText('Cellular Respiration', { exact: true }).click()
        await page.locator('.ProseMirror').waitFor()
        await shot(page)
      },
      'phone-study': async (shot) => {
        const page = await open({ phone: true })
        await page.locator('.tab-bar button', { hasText: 'Study' }).click()
        await until(page, '.fc.kind-basic', '')
        await page.locator('.reveal-btn').click()
        await shot(page)
      },
    },
  },
  {
    start: { withAi: true },
    pictures: {
      'ai-answer': async (shot) => {
        const page = await open()
        await note(page, 'Mitochondria')
        await addLine(page, QUESTION)
        await sleep(2500) // saved, and then linked again
        await shot(page)
        await sleep(1500) // saved for the next pictures
      },
      'ai-change': async (shot) => {
        const page = await open()
        await prepared(page)
        await select(page, DNA)
        await page.locator('.bubble').getByRole('button', { name: /Change/ }).click()
        await shot(page)
      },
      'ai-explain': async (shot) => {
        const page = await open()
        await note(page, 'Mitochondria')
        await page.locator('.note-top').getByRole('button', { name: 'Study' }).click()
        await until(page, '.fc.kind-basic', 'citric acid')
        await page.keyboard.press('Space')
        await page.locator('.ai-explain-btn').click()
        await page.getByText('Cycle in the centre').waitFor()
        await shot(page)
      },
      'ai-chat': async (shot) => {
        const page = await open()
        await prepared(page)
        await select(page, DNA)
        await page.locator('.note-top').getByRole('button', { name: 'AI', exact: true }).click()
        await page.locator('.ai-starters button').first().click()
        await page.locator('.ai-undo .btn').waitFor()
        await sleep(1500)
        await shot(page)
      },
    },
  },
]

/** The note about mitochondria with the card the AI has answered. */
async function prepared(page) {
  await note(page, 'Mitochondria')
  if (await page.getByText('Two – a smooth').count()) return
  if (await page.getByText(QUESTION.slice(0, 40)).count()) {
    await page.locator('.ProseMirror > p').last().click()
    await sleep(200)
    await page.keyboard.press('End')
    await page.keyboard.type(ANSWERS[0][1])
  } else await addLine(page, QUESTION + ANSWERS[0][1])
  await sleep(1500)
}

/** Goes on in the study session until this card comes. */
async function until(page, card, text) {
  await page.locator('.fc').first().waitFor()
  for (let i = 0; !(await page.locator(card, { hasText: text }).count()); i++) {
    if (i > 40) throw new Error(`no card ${card} ${text}`)
    if (await page.locator('.reveal-btn').count()) await page.locator('.reveal-btn').click()
    else await page.locator('.grade-btn.easy, .grade-btn').last().click()
    await sleep(350)
  }
}

async function stills() {
  let made = 0
  for (const group of groups) {
    const names = Object.keys(group.pictures).filter((n) => !only.length || only.includes(n))
    if (!names.length) continue
    const synapse = await start(group.start)
    for (const name of names) {
      const shot = async (page) => {
        await page.evaluate(() => document.fonts.ready)
        await page.locator('.side-status').waitFor({ state: 'detached' }) // all notes are linked
        await sleep(900) // animations
        await page.screenshot({ path: join(out, `${name}.png`), caret: 'hide' })
        await page.context().close()
      }
      try {
        await group.pictures[name](shot)
        console.log('ok  ', name)
        made++
      } catch (e) {
        console.log('FAIL', name, e.message.split('\n').slice(0, 4).join(' | '))
        process.exitCode = 1
      }
    }
    await synapse.stop()
  }
  console.log(`${made} pictures in ${out}`)
}

// ---- the animations --------------------------------------------------------------------------

const WIDE = { width: 1280, height: 760 }
/** Playwright has no mouse pointer of its own. */
const pointer = () => {
  const draw = () => {
    const dot = document.createElement('div')
    dot.style.cssText = 'position:fixed;z-index:99999;left:0;top:0;width:18px;height:18px;margin:-9px;border-radius:50%;background:rgba(47,111,223,.35);border:1.5px solid rgba(47,111,223,.8);pointer-events:none;transition:scale .12s;translate:-50px -50px'
    document.documentElement.append(dot)
    addEventListener('mousemove', (e) => (dot.style.translate = `${e.clientX}px ${e.clientY}px`), true)
    addEventListener('mousedown', () => (dot.style.scale = '.65'), true)
    addEventListener('mouseup', () => (dot.style.scale = '1'), true)
  }
  addEventListener('DOMContentLoaded', draw)
}

/** Records what `play` does in the page and turns it into a GIF. */
async function record(name, play) {
  const page = await open(WIDE)
  await page.context().addInitScript(pointer)
  await page.reload()
  await page.locator('.home h1').waitFor()
  await sleep(500)
  const frames = join(dir, name)
  mkdirSync(frames)
  const cast = await page.context().newCDPSession(page)
  const shots = []
  cast.on('Page.screencastFrame', ({ data, metadata, sessionId }) => {
    const file = join(frames, `${shots.length}.png`)
    writeFileSync(file, Buffer.from(data, 'base64'))
    shots.push([file, metadata.timestamp])
    cast.send('Page.screencastFrameAck', { sessionId }).catch(() => {})
  })
  await cast.send('Page.startScreencast', { format: 'png' })
  await play(page).catch(async (e) => {
    await page.screenshot({ path: join(out, `${name}-failed.png`) })
    throw e
  })
  const end = Date.now() / 1000
  await cast.send('Page.stopScreencast')
  await page.context().close()
  const list = shots.map(([file, at], i) => `file '${file}'\nduration ${Math.max(0.01, (shots[i + 1]?.[1] ?? end) - at).toFixed(3)}`)
  writeFileSync(join(frames, 'list.txt'), `${list.join('\n')}\nfile '${shots.at(-1)[0]}'\n`)
  const filter = `fps=12,scale=960:570:flags=lanczos,split[a][b];[a]palettegen=max_colors=256:stats_mode=diff[p];[b][p]paletteuse=dither=none:diff_mode=rectangle`
  execFileSync('ffmpeg', ['-v', 'error', '-y', '-f', 'concat', '-safe', '0', '-i', join(frames, 'list.txt'), '-vf', filter, '-loop', '0', join(out, `${name}.gif`)])
  console.log('ok  ', `${name}.gif`)
}

/** Moves the pointer there like a hand and clicks. */
async function click(page, target, wait = 700) {
  const box = await target.boundingBox()
  await page.mouse.move(box.x + Math.min(box.width / 2, 80), box.y + box.height / 2, { steps: 14 })
  await sleep(250)
  await page.mouse.down()
  await sleep(80)
  await page.mouse.up()
  await sleep(wait)
}
const studyThis = (page) => click(page, page.locator('.note-top').getByRole('button', { name: 'Study' }), 1200)
const inSidebar = (page, title) => page.locator('.tree-row', { hasText: title }).first()

async function animations() {
  if (!only.length || only.includes('demo')) {
    const synapse = await start({ learned: true })
    await record('demo', async (page) => {
      await sleep(700)
      await click(page, inSidebar(page, 'Photosynthesis'), 1300)
      await click(page, page.locator('.ProseMirror > p').last(), 200)
      await page.keyboard.press('End')
      await sleep(150)
      await page.keyboard.press('Enter')
      await page.keyboard.type('What gives leaves their color? >> Chlorophyll, which absorbs red and blue light', { delay: 42 })
      await sleep(1800)
      await studyThis(page)
      await click(page, page.locator('.reveal-btn'), 1300)
      await click(page, page.locator('.grade-btn').nth(2), 1100)
      await click(page, page.locator('.sidebar .nav-item', { hasText: 'Graph' }), 3800)
      await click(page, page.getByRole('tab', { name: 'Knowledge' }), 1800)
      const slider = await page.locator('.graph-time input[type=range]').boundingBox()
      await page.mouse.move(slider.x + 8, slider.y + slider.height / 2, { steps: 12 })
      await page.mouse.down()
      await page.mouse.move(slider.x + slider.width * 0.72, slider.y + slider.height / 2, { steps: 45 })
      await page.mouse.up()
      await sleep(2500)
    })
    await synapse.stop()
  }
  if (!only.length || only.includes('ai-demo')) {
    const synapse = await start({ withAi: true })
    await record('ai-demo', async (page) => {
      await click(page, inSidebar(page, 'Mitochondria'), 1000)
      await click(page, page.locator('.ProseMirror > p').last(), 200)
      await page.keyboard.press('End')
      await sleep(150)
      await page.keyboard.press('Enter')
      await page.keyboard.type(QUESTION, { delay: 40 })
      await sleep(700)
      await click(page, page.getByRole('button', { name: 'Answer' }).first(), 2600)
      await select(page, DNA)
      await sleep(500)
      await click(page, page.locator('.bubble').getByRole('button', { name: /Explain/ }), 5500)
      await click(page, page.locator('.ai-panel').getByRole('button', { name: 'New conversation' }), 500)
      await click(page, page.locator('.ai-starters button').first(), 4600)
      await click(page, page.locator('.ai-panel').getByRole('button', { name: 'Close' }), 500)
      await page.mouse.move(700, 400)
      await page.mouse.wheel(0, -2000)
      await sleep(500)
      await studyThis(page)
      await page.keyboard.press('Space')
      await until(page, '.fc.kind-basic', 'citric acid')
      await page.keyboard.press('Space')
      await sleep(900)
      await click(page, page.locator('.ai-explain-btn'), 6000)
    })
    await synapse.stop()
  }
}

// ---- run -------------------------------------------------------------------------------------

mkdirSync(out, { recursive: true })
await new Promise((ready, failed) => ai.once('error', failed).listen(port + 2, '127.0.0.1', ready))
try {
  browser = await playwright.chromium.launch(process.env.CHANNEL ? { channel: process.env.CHANNEL } : {})
  if (gifs) await animations()
  else await stills()
} finally {
  await browser?.close()
  for (const c of children) c.kill()
  ai.close()
  await sleep(300)
  rmSync(dir, { recursive: true, force: true })
}
