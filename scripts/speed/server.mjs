// Measures the server: node scripts/speed/server.mjs <binary> <notes> [port]
// First start (reads all files), second start, then what the usual requests cost.
import { spawn, execFileSync } from 'node:child_process'
import { existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'

const [bin, notes, port = '9520'] = process.argv.slice(2)
const B = `http://127.0.0.1:${port}`
const dir = mkdtempSync(join(tmpdir(), 'speed-'))
execFileSync(process.execPath, [join(import.meta.dirname, 'vault.mjs'), join(dir, 'v'), notes])
const sleep = (ms) => new Promise((ok) => setTimeout(ok, ms))
const row = (name, ...v) => console.log(name.padEnd(34), v.join('  '))
let child
const cpu = () => {
  const f = readFileSync(`/proc/${child.pid}/stat`, 'utf8').split(') ')[1].split(' ')
  return (Number(f[11]) + Number(f[12])) * 10
}
const memory = () => Math.round(Number(readFileSync(`/proc/${child.pid}/status`, 'utf8').match(/VmRSS:\s+(\d+)/)[1]) / 1024)
const begin = async () => {
  const t = performance.now()
  child = spawn(bin, [], { stdio: 'ignore', env: { ...process.env, PORT: port, SYNAPSE_VAULT: join(dir, 'v'), SYNAPSE_DB: join(dir, 'n.db'), SYNAPSE_CONFIG_DIR: join(dir, 'c'), SYNAPSE_MODEL: '' } })
  while (!(await fetch(`${B}/api/status`).then((r) => r.ok, () => false))) await sleep(15)
  return Math.round(performance.now() - t)
}
const end = () => new Promise((ok) => (child.on('exit', ok), child.kill()))
/** Median time, processor time and size on the way. */
const ask = async (name, path, init, times = 9) => {
  const t = []
  let size = 0, status
  const c = cpu()
  for (let i = 0; i < times; i++) {
    const a = performance.now()
    const r = await fetch(B + path, typeof init === 'function' ? init(i) : init)
    size = (await r.arrayBuffer()).byteLength
    status = r.status
    t.push(performance.now() - a)
  }
  row(name, `${t.sort((a, b) => a - b)[times >> 1].toFixed(1)} ms`, `cpu ${((cpu() - c) / times).toFixed(1)} ms`, `${size} B`, status)
}
try {
  row('first start (reads the files)', `${await begin()} ms`)
  await end()
  row('start', `${await begin()} ms`, `${memory()} MB`)
  const J = async (path, method, body) => (await fetch(B + path, { method, headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) })).json()
  const list = (await (await fetch(`${B}/api/tree`)).json()).notes
  const long = list.find((x) => x.title === 'Lang')
  for (let i = 0; i < 3; i++) await J('/api/exams', 'POST', { name: `Klausur ${i}`, date: new Date(Date.now() + (9 + i * 20) * 864e5).toISOString().slice(0, 10), note_ids: list.filter((_, k) => k % 8 === i).map((x) => x.id) })
  // half of the cards were learned before
  if (existsSync('/usr/bin/python3')) execFileSync('python3', ['-c', "import sqlite3,sys,time\nd=sqlite3.connect(sys.argv[1],timeout=9)\nn=int(time.time()*1000)\nd.execute('update cards set state=2,stability=3+id%40,difficulty=5,reps=3,last_review=?-86400000*(id%20),due=?+86400000*(id%30-9) where id%2=0',(n,n))\nd.executemany('insert into review_log(card_id,ts,rating,state_before) select id,?,3,2 from cards where id%2=0',[(n-86400000*k,) for k in range(1,11)])\nd.commit()", join(dir, 'n.db')])
  // texts are still being read for questions
  let c, t = performance.now()
  do {
    c = cpu()
    await sleep(2100)
  } while (cpu() - c > 150 && performance.now() - t < 60_000)
  row('ready with everything after', `${Math.round((performance.now() - t) / 1000)} s`)
  c = cpu()
  await sleep(10_000)
  row('idle, no window', `cpu ${(cpu() - c) / 100} %`)
  const tag = (await fetch(`${B}/api/tree`)).headers.get('etag')
  await ask('tree', '/api/tree')
  await ask('tree, unchanged', '/api/tree', { headers: { 'If-None-Match': tag }, cache: 'no-store' })
  await ask('state', '/api/state')
  await ask('review/stats', '/api/review/stats')
  await ask('exams', '/api/exams')
  await ask('status', '/api/status')
  await ask('brain', '/api/brain')
  await ask('mastery', '/api/mastery')
  await ask('review/queue', '/api/review/queue')
  const card = (await (await fetch(`${B}/api/review/queue`)).json())[0]
  await ask('rate a card', `/api/cards/${card.id}/review`, { method: 'POST', body: '{"rating":3}' })
  await ask('graph', '/api/graph')
  await ask('search "zelle"', '/api/search?q=zelle')
  await ask('search "e"', '/api/search?q=e')
  await ask('offline/pack', '/api/offline/pack')
  await ask('open the long note', `/api/notes/${long.id}`)
  const text = JSON.parse((await (await fetch(`${B}/api/notes/${long.id}`)).json()).content)
  await ask('save the long note', `/api/notes/${long.id}`, (i) => ((text.content[1].content = [{ type: 'text', text: `neu ${i}` }]), { method: 'PUT', body: JSON.stringify({ title: 'Lang', content: JSON.stringify(text), editor: 'x' }) }))
  row('memory', `${memory()} MB`)
} finally {
  await end()
  rmSync(dir, { recursive: true, force: true })
}
