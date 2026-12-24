import { usePhone } from '../useMedia'
import { useEffect, useMemo, useState } from 'react'
import type { NoteSummary } from '../api'
import { Icon } from '../components/Icons'
import { compare } from '../history/diff'
import { DiffRow } from '../history/History'
import { Preview } from '../history/shared'
import { t } from '../i18n'
import type { Doc } from '../editor/doc'
import { INDEX, normalize, wikiApi, type Run, type Wiki, type WikiPageInfo } from './api'
import { indexMarkdown, indexTitle, linkTargets, mergeEdits, pageMarkdown, pageTitles } from './page'

interface Props {
  wiki: Wiki
  run: Run
  notes: NoteSummary[]
  onReload: () => Promise<void>
  onChanged: () => Promise<void> | void
  onOpenNote: (id: number) => void
  onDone: () => void
}

interface Proposal {
  key: string
  title: string
  kind: 'new' | 'change' | 'remove'
  /** the note as it is now */
  page?: WikiPageInfo
  before?: Doc
  /** what it would become */
  markdown: string
  /** the text of the AI alone, if that of the user was put together with it */
  base?: string
  after?: Doc
}

/** The proposals of a run: what is new, what changes, accepted one by one or all at once. */
export default function ReviewPages({ wiki, run, notes, onReload, onChanged, onOpenNote, onDone }: Props) {
  const [proposals, setProposals] = useState<Proposal[] | null>(null)
  const phone = usePhone()
  const [open, setOpen] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const [message, setMessage] = useState<string | null>(null)

  // the tree is loaded again every few seconds; only other titles matter here
  const own = new Set(wiki.pages.map((p) => p.note_id))
  const taken = notes.filter((n) => !own.has(n.id)).map((n) => n.title.trim().toLowerCase()).sort().join('\n')
  useEffect(() => {
    let stale = false
    makeProposals(wiki, run, new Set(taken.split('\n')))
      .then((p) => !stale && setProposals(p))
      .catch((e) => !stale && setError((e as Error).message))
    return () => {
      stale = true
    }
  }, [wiki, run, taken])

  if (!proposals) return <section className="wiki-box">{error ? <p className="error-text" role="alert">{error}</p> : <p>{t('Vorschläge werden vorbereitet …')}</p>}</section>

  const pages = proposals.filter((p) => p.key !== INDEX)
  /** The run after a decision; the topic of a removed page is not needed any more. */
  const decided = (r: Run, p: Proposal, yes: boolean): Run => {
    const next = structuredClone(r)
    next.proposed = next.proposed.filter((k) => k !== p.key)
    if (yes) next.accepted++
    if (p.kind === 'remove') delete next.state.topics[p.key]
    else if (!yes && next.state.topics[p.key]) {
      // the page keeps its old text, so the next proposal starts from that
      const was = wiki.state?.topics[p.key]
      if (was?.raw) Object.assign(next.state.topics[p.key], { raw: was.raw, summary: was.summary })
    }
    return next
  }
  const write = (p: Proposal) =>
    p.kind === 'remove'
      ? wikiApi.drop(wiki.id, { key: p.key, seen: p.page?.updated_at ?? 0 })
      : wikiApi.apply(wiki.id, { key: p.key, title: p.title, markdown: p.markdown, base: p.base, seen: p.page?.updated_at ?? 0 })

  const go = async (job: () => Promise<void>) => {
    if (busy) return
    setBusy(true)
    setError(null)
    setMessage(null)
    try {
      await job()
    } catch (e) {
      setError((e as Error).message)
    }
    await Promise.all([onReload(), onChanged()])
    setBusy(false)
  }
  const decide = (p: Proposal, yes: boolean) =>
    go(async () => {
      if (yes) await write(p)
      if (p.key !== INDEX) await wikiApi.saveRun(wiki.id, wiki.rev, decided(run, p, yes))
      setMessage(yes ? (p.kind === 'remove' ? t('„{title}“ liegt im Papierkorb.', { title: p.title }) : t('„{title}“ ist übernommen.', { title: p.title })) : t('„{title}“ bleibt, wie es war.', { title: p.title }))
    })
  // Pages that would go although the user worked on them are only removed one by one.
  const inOneGo = pages.filter((p) => !(p.kind === 'remove' && p.page?.edited))
  const all = () =>
    go(async () => {
      let r = run
      let rev = wiki.rev
      const failed: string[] = []
      for (const p of inOneGo) {
        try {
          await write(p)
        } catch {
          failed.push(p.title) // changed in the meantime: stays in the list
          continue
        }
        r = decided(r, p, true)
        rev = (await wikiApi.saveRun(wiki.id, rev, r)).rev
      }
      const now = await wikiApi.get(wiki.id)
      const index = now.pages.find((p) => p.key === INDEX && p.note_id)
      const md = await indexProposal(now, r)
      if (md && !index?.edited) await wikiApi.apply(wiki.id, { key: INDEX, title: indexTitle(now), markdown: md.markdown, base: md.base, seen: index?.updated_at ?? 0 })
      if (!failed.length && inOneGo.length === pages.length) {
        await wikiApi.saveRun(wiki.id, rev, null, tidy(r, now))
        return onDone()
      }
      if (failed.length) throw new Error(t('Nicht übernommen, weil inzwischen geändert: {titles}', { titles: failed.join(', ') }))
      setMessage(t('Alles übernommen.'))
    })
  const finish = () =>
    go(async () => {
      let r = run
      for (const p of pages) r = decided(r, p, false)
      await wikiApi.saveRun(wiki.id, wiki.rev, null, tidy(r, wiki))
      onDone()
    })
  const discard = () => confirm(t('Alle Vorschläge verwerfen? Beim nächsten Mal wird alles neu gelesen.')) && go(async () => {
    await wikiApi.saveRun(wiki.id, wiki.rev, null)
    onDone()
  })

  const badge = { new: t('neu'), change: t('geändert'), remove: t('entfernen') }
  const choice = (p: Proposal) => (
    <span className="wiki-choice">
      <button className="btn small" disabled={busy} onClick={() => decide(p, true)}>{p.kind === 'remove' ? t('Entfernen') : t('Übernehmen')}</button>
      {p.key !== INDEX && <button className="btn small ghost" disabled={busy} onClick={() => decide(p, false)}>{p.kind === 'remove' ? t('Behalten') : t('Ablehnen')}</button>}
    </span>
  )
  return (
    <section className="wiki-review">
      <div className="wiki-review-head">
        <h2>{pages.length === 0 ? t('Keine offenen Vorschläge') : pages.length === 1 ? t('1 Vorschlag') : t('{n} Vorschläge', { n: pages.length })}</h2>
        {inOneGo.length > 0 && <button className="btn primary" disabled={busy} onClick={all}>{t('Alle übernehmen')}</button>}
        {pages.length === 0 && <button className="btn primary" disabled={busy} onClick={finish}>{t('Fertig')}</button>}
      </div>
      {message && <p className="trash-message" role="status">{message}</p>}
      {error && <p className="error-text" role="alert">{error}</p>}
      {run.problems.length > 0 && (
        <details className="wiki-more" open={pages.length === 0 && run.accepted === 0}>
          <summary>{run.problems.length === 1 ? t('1 Hinweis') : t('{n} Hinweise', { n: run.problems.length })}</summary>
          <ul>{run.problems.map((p, i) => <li key={i}>{p}</li>)}</ul>
        </details>
      )}
      <ul className="wiki-proposals">
        {proposals.map((p) => (
          <li key={p.key}>
            <div className="wiki-proposal">
              <button className="brain-name" aria-expanded={open === p.key} onClick={() => setOpen(open === p.key ? null : p.key)}>
                <Icon name="chevron" /> <span>{p.title}</span> <small className={`wiki-tag ${p.kind}`}>{badge[p.kind]}</small>
              </button>
              {!phone && choice(p)}
            </div>
            {p.page?.edited && (
              <p className="wiki-edited">
                {p.kind === 'remove' ? t('Du hast an dieser Seite geschrieben. Ihre Quellen gibt es nicht mehr.')
                : p.key === INDEX ? t('Diese Seite hast du bearbeitet. Deine Änderungen bleiben erhalten.')
                : t('Du hast diese Seite bearbeitet. Dein Text bleibt stehen, Neues kommt dazu.')}
              </p>
            )}
            {open === p.key && <Details p={p} onOpenNote={onOpenNote} />}
            {phone && open === p.key && choice(p)}
          </li>
        ))}
      </ul>
      {pages.length > 0 && (
        <p className="brain-foot">
          <button className="link-btn" disabled={busy} onClick={finish}>{t('Den Rest ablehnen und fertig')}</button>
          {run.accepted === 0 && <>{' · '}<button className="link-btn" disabled={busy} onClick={discard}>{t('Alles verwerfen')}</button></>}
        </p>
      )}
    </section>
  )
}

function Details({ p, onOpenNote }: { p: Proposal; onOpenNote: (id: number) => void }) {
  const diff = useMemo(() => (p.before && p.after ? compare(p.before, p.after) : null), [p.before, p.after])
  return (
    <div className="hist-text wiki-detail" tabIndex={0}>
      {p.kind === 'remove' && <p>{t('Keine der Quellen sagt noch etwas zu diesem Thema. Die Seite käme in den Papierkorb.')} {p.page?.note_id && <button className="link-btn" onClick={() => onOpenNote(p.page!.note_id!)}>{t('Seite öffnen')}</button>}</p>}
      {p.kind === 'new' && p.after && <Preview doc={p.after} />}
      {diff && (
        <>
          <p className="hist-legend">
            <del>{t('fällt weg')}</del> {diff.removed === 1 ? t('1 Wort') : t('{n} Wörter', { n: diff.removed })}
            <ins>{t('kommt dazu')}</ins> {diff.added === 1 ? t('1 Wort') : t('{n} Wörter', { n: diff.added })}
          </p>
          {diff.rows.map((r, i) => <DiffRow key={i} row={r} />)}
        </>
      )}
    </div>
  )
}

/** Topics no source says anything about any more, and that have no page either, are forgotten. */
function tidy(run: Run, wiki: Wiki) {
  const { state } = structuredClone(run)
  for (const [key, topic] of Object.entries(state.topics)) if (!topic.facts.length && !current(wiki, key)) delete state.topics[key]
  return state
}

const current = (wiki: Wiki, key: string) => wiki.pages.find((p) => p.key === key && p.note_id)

/** New text for a page that exists: what the user did to it stays. */
async function against(page: WikiPageInfo | undefined, markdown: string): Promise<{ markdown: string; doc: Doc; base?: string }> {
  const theirs = await normalize(markdown)
  if (!page?.edited) return theirs
  // Remembered is what the AI wrote: with the user's text in it, the next update would take that for its own and drop it.
  return { ...(await normalize(mergeEdits(page.base, page.markdown ?? '', theirs.markdown))), base: theirs.markdown }
}

/** The entry page for the pages there are now; null if it would not change or there is nothing to list. */
async function indexProposal(wiki: Wiki, run: Run) {
  if (!wiki.pages.some((p) => p.key !== INDEX && p.note_id && run.state.topics[p.key])) return null
  const page = current(wiki, INDEX)
  const next = await against(page, indexMarkdown(wiki, run.state))
  return page?.markdown === next.markdown ? null : next
}

async function makeProposals(wiki: Wiki, run: Run, taken: Set<string>): Promise<Proposal[]> {
  const out: Proposal[] = []
  const add = async (key: string, title: string, page: WikiPageInfo | undefined, next: { markdown: string; doc: Doc; base?: string }) =>
    out.push({ key, title, kind: page ? 'change' : 'new', page, markdown: next.markdown, base: next.base, after: next.doc, before: page && (await normalize(page.markdown ?? '')).doc })
  const { state } = run
  const titles = pageTitles(wiki, state, taken)
  const targets = linkTargets(state, titles)
  for (const key of run.proposed) {
    const topic = state.topics[key]
    if (!topic?.raw) continue
    const page = current(wiki, key)
    await add(key, titles.get(key)!, page, await against(page, pageMarkdown(topic.raw, topic, state, targets)))
  }
  out.sort((a, b) => a.title.localeCompare(b.title))
  for (const [key, topic] of Object.entries(state.topics)) {
    const page = current(wiki, key)
    if (!topic.facts.length && page) out.push({ key, title: page.title ?? topic.title, kind: 'remove', page, markdown: '' })
  }
  const index = await indexProposal(wiki, run)
  if (index) await add(INDEX, indexTitle(wiki), current(wiki, INDEX), index)
  return out
}
