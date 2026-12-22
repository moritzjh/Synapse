/**
 * Works through a wiki: reads the sources, then writes the pages, one request after the other.
 *
 * It lives outside of the page components, so it goes on while the user looks at something else, and
 * saves after every request, so nothing paid for is lost when the window is closed. It writes no notes:
 * all it produces are proposals.
 */
import { useSyncExternalStore } from 'react'
import { chat, type ChatRequest } from '../ai/client'
import { t } from '../i18n'
import type { Passage } from '../ask/api'
import { wikiApi, type Run, type Source, type State, type Wiki } from './api'
import { addFact, BATCH_CHARS, changedTopics, emptyState, factsRequest, MAX_FACTS, MAX_TOPICS, oldNumber, readFacts, refOf, removeSource, takeBatch, type Found } from './facts'
import { pageRequest, readPage } from './page'

const MAX_ANSWER = 200_000 // an answer that never ends

export interface Job {
  wiki: number
  run: Run
  /** what is being done right now */
  doing: string
  running: boolean
  /** version of the saved work, see Wiki.rev */
  rev: number
  /** why it stopped by itself */
  error?: string
}

let job: Job | null = null
let abort: AbortController | null = null
const listeners = new Set<() => void>()
const show = (next: Job | null) => {
  job = next
  listeners.forEach((l) => l())
}

export const useJob = (): Job | null =>
  useSyncExternalStore(
    (l) => {
      listeners.add(l)
      return () => listeners.delete(l)
    },
    () => job,
  )

export const isRunning = () => !!job?.running
export const stop = () => abort?.abort()
export const clearJob = () => !job?.running && show(null)

// ---- planning ------------------------------------------------------------------------------------

export interface Plan {
  /** sources to read: new or changed */
  read: Source[]
  /** no longer among the sources */
  gone: string[]
  /** cannot be read */
  skipped: Source[]
  chars: number
  /** expected requests */
  low: number
  high: number
  limit: number
}

export function planRun(wiki: Wiki, sources: Source[]): Plan {
  const state = wiki.state ?? emptyState()
  const usable = sources.filter((s) => s.status === 'ok' && s.chars > 0)
  const read = usable.filter((s) => state.sources[s.key]?.hash !== s.hash)
  const listed = new Set(sources.map((s) => s.key))
  const gone = Object.keys(state.sources).filter((k) => !listed.has(k))
  const chars = read.reduce((n, s) => n + s.chars, 0)
  const batches = Math.ceil(read.reduce((n, s) => n + Math.max(s.chars, BATCH_CHARS / 12), 0) / (BATCH_CHARS * 0.85))
  // pages that surely change: topics of the sources that are read again or gone
  const touched = new Set([...gone, ...read.map((s) => s.key)])
  const pages = Object.values(state.topics).filter((x) => !x.raw || x.facts.some((f) => f.r.some((r) => touched.has(r.s)))).length
  const known = Object.keys(state.topics).length
  const low = batches + Math.max(pages ? 1 : 0, Math.min(batches, MAX_TOPICS - known))
  const high = batches + Math.min(MAX_TOPICS, pages + batches * 6)
  return { read, gone, skipped: sources.filter((s) => !usable.includes(s)), chars, low, high: Math.max(low, high), limit: Math.max(low, high) + Math.ceil(high / 3) + 2 }
}

export function newRun(wiki: Wiki, plan: Plan): Run {
  const state: State = structuredClone(wiki.state ?? emptyState())
  for (const key of plan.gone) removeSource(state, key)
  return { phase: 'read', used: 0, limit: plan.limit, expected: plan.high, queue: plan.read.map((s) => s.key), at: 0, old: [], write: [], proposed: [], accepted: 0, state, problems: [] }
}

// ---- working -------------------------------------------------------------------------------------

/** A reason to pause that is not an error of the program. */
class Pause extends Error {}

/** Starts or continues; returns when it is done, stopped or paused. Everything is saved by then. */
export async function work(wiki: Wiki, run: Run): Promise<void> {
  if (job?.running) return
  run = structuredClone(run)
  let rev = wiki.rev
  let good = 0 // usable answers
  let bad = 0 // things given up on since the last usable answer
  const ctrl = (abort = new AbortController())
  const saved = async () => {
    rev = (await wikiApi.saveRun(wiki.id, rev, run)).rev
    show({ ...job!, run: structuredClone(run), rev })
  }
  const doing = (text: string) => show({ ...job!, doing: text })
  show({ wiki: wiki.id, run, doing: '', running: true, rev })

  /** One request; null = the answer could not be used. */
  const ask = async <T>(req: ChatRequest, read: (answer: string) => T | null): Promise<T | null> => {
    if (ctrl.signal.aborted) throw new Pause()
    if (run.used >= run.limit) throw new Pause(t('Es waren mehr Anfragen nötig als erwartet. Deshalb wartet Synapse auf dich.'))
    run.used++
    const own = new AbortController()
    const cancel = () => own.abort()
    ctrl.signal.addEventListener('abort', cancel)
    let answer = ''
    let endless = false
    try {
      answer = await chat(req, (text) => {
        if (text.length > MAX_ANSWER) {
          endless = true
          own.abort()
        }
      }, own.signal)
    } catch (e) {
      if (ctrl.signal.aborted) throw new Pause()
      if (!endless) throw e // the provider: no key, no money, too many requests
    } finally {
      ctrl.signal.removeEventListener('abort', cancel)
    }
    const result = endless ? null : read(answer)
    if (result !== null) {
      good++
      bad = 0
    }
    return result
  }
  /** A single passage or page did not work out. One can be bad luck; several in a row are the model. */
  const gaveUp = () => {
    if (++bad >= (good ? 4 : 2)) throw new Pause(t('Die KI hat mehrmals hintereinander unbrauchbar geantwortet. Vielleicht hilft ein anderes Modell.'))
  }

  // ---- reading: statements out of the sources

  const texts = new Map<string, { title: string; hash: string; passages: Passage[] }>()
  const textOf = async (key: string) => {
    if (!texts.has(key)) {
      const got = await wikiApi.text(wiki.id, key).catch((e) => {
        if ((e as { status?: number }).status === 404) return null // deleted meanwhile
        throw e
      })
      texts.set(key, got ?? { title: '', hash: '', passages: [] })
    }
    return texts.get(key)!
  }
  const readNext = async () => {
    // fill one request with the next sources; a long one takes several
    const batch: { key: string; p: Passage }[] = []
    const most = run.most ?? Infinity
    const done: string[] = [] // sources that end within this request
    let room = BATCH_CHARS
    let at = run.at
    for (const key of run.queue) {
      const src = await textOf(key)
      if (at > 0 && run.reading && src.hash !== run.reading.hash) return void (run.at = 0) // edited meanwhile: from the start
      const part = takeBatch(src.passages, at, room).slice(0, most - batch.length)
      if (batch.length && part.length && part.reduce((n, p) => n + p.text.length, 0) > room) break
      batch.push(...part.map((p) => ({ key, p })))
      room -= part.reduce((n, p) => n + p.text.length, 0)
      if (at + part.length < src.passages.length) break
      done.push(key)
      at = 0
      if (room < BATCH_CHARS / 10 || batch.length >= most) break
    }
    const names = [...new Set(batch.map((b) => b.key))]
    doing(t('Liest „{title}“', { title: texts.get(names[0] ?? run.queue[0])?.title || t('Ohne Titel') }) + (names.length > 1 ? ' ' + t('und {n} weitere', { n: names.length - 1 }) : ''))
    const failed = new Set<string>()
    let found: Found[] = []
    if (batch.length) {
      const got = await ask(factsRequest(batch.map((b) => b.p), Object.values(run.state.topics).map((x) => x.title)), (a) => readFacts(a, batch.length))
      if (got) found = got
      else if (batch.length > 1) return void (run.most = Math.ceil(batch.length / 2)) // maybe too much for one answer
      else {
        gaveUp()
        failed.add(batch[0].key)
      }
      run.most = got ? most * 2 : 4 // slowly back to normal
      if (run.most > 100) delete run.most
    }

    // From here on nothing can be interrupted: a request that was stopped is simply made again.
    const before = new Map(names.map((key) => [key, run.at > 0 && key === run.queue[0] ? run.old : removeSource(run.state, key)]))
    let full = false
    for (const f of found) {
      const from = f.from.map((n) => batch[n - 1])
      const known = from.map((x) => oldNumber(before.get(x.key) ?? [], f.title, f.text)).find(Boolean)
      full = !addFact(run.state, f.title, f.text, from.map((x) => refOf(x.key, x.p)), known) || full
    }
    const note = t('Es gibt schon {n} Themen, mehr werden nicht angelegt.', { n: MAX_TOPICS })
    if (full && !run.problems.includes(note)) run.problems.push(note)
    for (const key of done) {
      const { title, hash } = texts.get(key)!
      if (hash) run.state.sources[key] = { hash, title, ...(key.startsWith('pdf:') ? { kind: 'pdf' as const, pdf: key.slice(4) } : { kind: 'note' as const }) }
    }
    for (const key of failed) {
      // everything stays as it was for this source, and it is offered again next time
      removeSource(run.state, key)
      for (const o of before.get(key) ?? []) addFact(run.state, o.topic, o.fact.t, [o.ref], o.fact)
      const was = wiki.state?.sources[key]
      if (was) run.state.sources[key] = { ...was, hash: '' }
      run.problems.push(t('„{title}“ konnte nicht ausgewertet werden und wird beim nächsten Mal wieder angeboten.', { title: texts.get(key)?.title || t('Ohne Titel') }))
      done.push(key)
    }
    const rest = names.find((k) => !done.includes(k)) // read in part
    if (rest) {
      const count = batch.filter((b) => b.key === rest).length
      run.at = (rest === run.queue[0] ? run.at : 0) + count
      run.old = before.get(rest) ?? []
      const src = texts.get(rest)!
      // its place is needed for the links of what was read so far
      run.reading = { hash: src.hash, title: src.title, kind: rest.startsWith('pdf:') ? 'pdf' : 'note' }
    } else {
      run.at = 0
      run.old = []
      run.reading = undefined
    }
    run.queue = run.queue.filter((k) => !done.includes(k))
  }

  // ---- writing: a page from the statements

  const writeNext = async () => {
    const key = run.write[0]
    const topic = run.state.topics[key]
    if (topic) {
      doing(t('Schreibt „{title}“', { title: topic.title }))
      const others = Object.entries(run.state.topics).filter(([k, x]) => k !== key && x.facts.length).map(([, x]) => x.title)
      const req = pageRequest(topic, others, run.state)
      const read = (a: string) => readPage(a, topic)
      const page = (await ask(req, read)) ?? (await ask(req, read))
      if (page) {
        topic.raw = page.raw
        topic.summary = page.summary
        if (!run.proposed.includes(key)) run.proposed.push(key)
        if (page.dropped) run.problems.push(page.dropped === 1 ? t('„{title}“: 1 Stelle ohne Quelle wurde weggelassen.', { title: topic.title }) : t('„{title}“: {n} Stellen ohne Quelle wurden weggelassen.', { title: topic.title, n: page.dropped }))
        if (topic.facts.length > MAX_FACTS) run.problems.push(t('„{title}“ ist sehr groß: Nur die ersten {n} Aussagen stehen auf der Seite.', { title: topic.title, n: MAX_FACTS }))
      } else {
        run.problems.push(t('Die Seite „{title}“ ist nicht gelungen und wird beim nächsten Mal wieder angeboten.', { title: topic.title }))
        delete topic.raw
        run.write = run.write.filter((k) => k !== key)
        gaveUp()
      }
    }
    run.write = run.write.filter((k) => k !== key)
  }

  let error: string | undefined
  try {
    while (run.phase !== 'review') {
      if (run.phase === 'read') {
        if (run.queue.length) await readNext()
        else {
          run.write = changedTopics(wiki.state ?? emptyState(), run.state)
          run.expected = run.used + run.write.length
          run.phase = 'write'
        }
      } else if (run.write.length) await writeNext()
      else run.phase = 'review'
      await saved()
    }
  } catch (e) {
    error = e instanceof Pause ? e.message || undefined : (e as Error).message
    await saved().catch((s) => void (error = (s as Error).message))
  }
  show({ ...job!, run: structuredClone(run), running: false, doing: '', error })
}
