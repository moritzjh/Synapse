import Hint from '../components/Hint'
import BarEnd from '../components/BarEnd'
import { usePhone } from '../useMedia'
import { useBack } from '../back'
import MoreMenu from '../components/MoreMenu'
import AiProblem from '../ai/Problem'
import { useCallback, useEffect, useRef, useState } from 'react'
import type { Tree } from '../api'
import { PROVIDERS, resolved, useAi } from '../ai/client'
import { askApi, type PdfSource, type Scope } from '../ask/api'
import { addPdf, readNewPdfs } from '../ask/pdfText'
import SourcePicker, { scopeLabel } from '../ask/SourcePicker'
import { Icon } from '../components/Icons'
import { CopyButton } from '../history/shared'
import { locale, t } from '../i18n'
import { INDEX, wikiApi, type Run, type Source, type Wiki, type WikiSummary } from './api'
import { indexTitle } from './page'
import ReviewPages from './ReviewPages'
import { clearJob, newRun, planRun, stop, useJob, work } from './runner'

interface Props {
  tree: Tree
  onOpenNote: (id: number) => void
  onSettings: () => void
  onChanged: () => Promise<void> | void
}

let last: number | null = null // coming back from a page shows the same wiki

const number = (n: number) => n.toLocaleString(locale)
const pagesLabel = (n: number) => (n === 1 ? t('1 Seite') : t('{n} Seiten', { n }))
const sourcesLabel = (n: number) => (n === 1 ? t('1 Quelle') : t('{n} Quellen', { n }))

/** AI wiki: all wikis, or one of them. */
export default function WikiPage(props: Props) {
  const [id, setId] = useState<number | null>(last)
  const open = (next: number | null) => setId((last = next))
  return id === null ? <WikiList {...props} onOpen={open} /> : <WikiDetail key={id} {...props} id={id} onBack={() => open(null)} />
}

/** PDFs that can be picked; new ones are read first. */
function usePdfs() {
  const [pdfs, setPdfs] = useState<PdfSource[]>([])
  const [reading, setReading] = useState<Record<string, string>>({})
  const alive = useRef(true)
  const load = useCallback(async () => {
    const show = () => askApi.sources().then((s) => alive.current && setPdfs(s.pdfs)).catch(() => {})
    await show()
    await readNewPdfs((pdf, p, n) => alive.current && setReading((r) => ({ ...r, [pdf.name]: t('Seite {p} von {n} wird gelesen', { p, n }) }))).catch(() => {})
    if (alive.current) setReading({})
    await show()
  }, [])
  useEffect(() => {
    alive.current = true
    void load()
    return () => void (alive.current = false)
  }, [load])
  return { pdfs, reading, load }
}

function WikiList({ tree, onOpen, onSettings }: Props & { onOpen: (id: number) => void }) {
  const ai = useAi()
  const job = useJob()
  const [wikis, setWikis] = useState<WikiSummary[] | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [form, setForm] = useState<{ title: string; folder: string; scope: Scope } | null>(null)
  const [picking, setPicking] = useState(false)
  const [busy, setBusy] = useState(false)
  const { pdfs, reading, load } = usePdfs()
  useBack(() => setForm(null), !!form && !!wikis?.length)
  useEffect(() => {
    wikiApi.list().then(setWikis).catch((e) => setError((e as Error).message))
  }, [])

  const create = async () => {
    if (!form || busy) return
    setBusy(true)
    setError(null)
    try {
      onOpen((await wikiApi.create({ title: form.title.trim(), folder: form.folder.trim() || form.title.trim().replace(/[/\\]/g, '-'), scope: form.scope })).id)
    } catch (e) {
      setError((e as Error).message)
      setBusy(false)
    }
  }

  return (
    <div className="scroll">
      <div className="page wiki-page">
        <header className="brain-head">
          <h1 className="page-title">{t('KI-Wiki')}</h1>
          {!form && !!wikis?.length && <button className="btn" onClick={() => setForm({ title: '', folder: '', scope: null })}><Icon name="plus" /> {t('Neues Wiki')}</button>}
        </header>
        <div className="wiki-intro"><Hint short={t('Deine KI macht aus Notizen und PDFs ein Wiki.')} full={t('Aus deinen Notizen und PDFs macht deine KI ein Wiki: Seiten zu Themen, untereinander verlinkt, mit einem Link zur Quelle hinter jeder Aussage. Deine Quellen ändert sie nicht, und geschrieben wird nur, was du annimmst.')} /></div>
        {!ai && (
          <div className="wiki-box">
            <p>{t('Dafür brauchst du eine eingerichtete KI.')}</p>
            <button className="btn" onClick={onSettings}>{t('Einstellungen')}</button>
          </div>
        )}
        {error && <p className="error-text" role="alert">{error}</p>}
        {(form || wikis?.length === 0) && (
          <form className="brain-form wiki-form" onSubmit={(e) => { e.preventDefault(); void create() }}>
            <label className="field">{t('Name')}<input type="text" autoFocus={!!form} maxLength={100} value={form?.title ?? ''} placeholder={t('Biologie-Wiki')} onChange={(e) => setForm({ folder: '', scope: null, ...form, title: e.target.value })} /></label>
            <label className="field">{t('Ordner für die Seiten')}<input type="text" maxLength={300} value={form?.folder ?? ''} placeholder={form?.title.trim() || t('wie der Name')} onChange={(e) => setForm({ title: '', scope: null, ...form, folder: e.target.value })} /></label>
            <div className="field">
              {t('Quellen')}
              <button type="button" className="btn wiki-scope" onClick={() => setPicking(true)}><Icon name="note" /> {scopeLabel(form?.scope ?? null, tree, pdfs)}</button>
            </div>
            <div className="set-row">
              <button className="btn primary" disabled={busy || !form?.title.trim()}>{t('Wiki anlegen')}</button>
              {!!wikis?.length && <button type="button" className="btn ghost" onClick={() => setForm(null)}>{t('Abbrechen')}</button>}
              <span className="brain-hint">{t('Es wird noch nichts an die KI geschickt.')}</span>
            </div>
          </form>
        )}
        {picking && (
          <SourcePicker
            heading={t('Quellen für das Wiki')} tree={tree} pdfs={pdfs} reading={reading} scope={form?.scope ?? null}
            onChange={(scope) => setForm({ title: '', folder: '', ...form, scope })}
            onAddPdf={async (files) => { for (const f of files) await addPdf(f); await load() }}
            onClose={() => setPicking(false)}
          />
        )}
        <ul className="brain-list">
          {wikis?.map((w) => (
            <li key={w.id}>
              <button className="brain-name" onClick={() => onOpen(w.id)}>
                <Icon name="book" /> <span>{w.title}</span> <small>{pagesLabel(w.pages)}</small>
                {(w.unfinished || job?.wiki === w.id) && <small className="wiki-tag">{job?.wiki === w.id && job.running ? t('läuft') : t('angefangen')}</small>}
              </button>
            </li>
          ))}
        </ul>
      </div>
    </div>
  )
}

function WikiDetail({ id, tree, onBack, onOpenNote, onSettings, onChanged }: Props & { id: number; onBack: () => void }) {
  const ai = useAi()
  const job = useJob()
  const [wiki, setWiki] = useState<Wiki | null>(null)
  const [sources, setSources] = useState<Source[] | null>(null)
  const [confirming, setConfirming] = useState(false)
  const [picking, setPicking] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const { pdfs, reading, load: loadPdfs } = usePdfs()
  const phone = usePhone()
  useBack(onBack)
  useBack(() => setConfirming(false), confirming)
  const mine = job?.wiki === id ? job : null
  const working = !!mine?.running

  const load = useCallback(async () => {
    try {
      const [w, s] = await Promise.all([wikiApi.get(id), wikiApi.sources(id)])
      setWiki(w)
      setSources(s)
    } catch (e) {
      setError((e as Error).message)
    }
  }, [id])
  // At the start (also when the work goes on already), when it ends, and when a PDF has been read.
  const started = useRef(false)
  useEffect(() => {
    if (working && started.current) return
    started.current = true
    void load()
  }, [load, working, pdfs])

  if (!wiki || !sources) return <div className="scroll"><div className="page">{error && <p className="error-text" role="alert">{error}</p>}</div></div>

  const settling = !!mine && !working && wiki.rev < mine.rev // it has just ended, its result is being loaded
  const run: Run | null = working || settling ? mine!.run : wiki.run
  const plan = planRun(wiki, sources)
  const target = ai ? resolved(ai) : null
  const host = target ? hostOf(target.baseUrl) : ''
  const local = /^(localhost|127\.0\.0\.1|\[?::1\]?)$/.test(host)
  const provider = ai?.provider ? (ai.provider === 'custom' ? host : PROVIDERS[ai.provider].label) : ''
  const fresh = plan.read.filter((s) => !wiki.state?.sources[s.key]).length
  const nothing = !plan.read.length && !plan.gone.length && plan.high === 0
  const busyElsewhere = !!job?.running && !mine

  const attempt = async (what: () => Promise<unknown>) => {
    setError(null)
    try {
      await what()
    } catch (e) {
      setError((e as Error).message)
    }
    await load()
  }
  const begin = (r: Run) => {
    setConfirming(false)
    setError(null)
    void work(wiki, r)
  }
  const proceed = () => {
    if (!run) return
    // the limit was the reason to stop: going on means agreeing to more
    const more = run.used >= run.limit ? Math.max(5, Math.ceil(run.limit / 2)) : 0
    begin({ ...run, limit: run.limit + more })
  }
  const saveRun = (r: Run | null) => attempt(async () => {
    await wikiApi.saveRun(id, wiki.rev, r)
    clearJob()
  })
  const forget = async () => {
    if (!confirm(t('„{title}“ nicht mehr als Wiki führen? Die Seiten bleiben als normale Notizen erhalten.', { title: wiki.title }))) return
    try {
      await wikiApi.forget(id)
      clearJob()
      onBack()
    } catch (e) {
      setError((e as Error).message)
    }
  }
  const pages = wiki.pages.filter((p) => p.note_id)
  const index = pages.find((p) => p.key === INDEX)

  return (
    <div className="scroll">
      <BarEnd>
        <MoreMenu items={[
          !run && { icon: 'note', label: t('Quellen ändern'), run: () => setPicking(true) },
          !working && { icon: 'x', label: t('Nicht mehr als Wiki führen'), run: () => void forget() },
        ]} />
      </BarEnd>
      <div className="page wiki-page">
        <button className="link-btn wiki-back" onClick={onBack}>{t('Alle Wikis')}</button>
        <h1 className="page-title">{wiki.title}</h1>
        <p className="page-sub">{t('Ordner „{folder}“', { folder: wiki.folder })}</p>
        {error && <p className="error-text" role="alert">{error}</p>}

        {(working || settling) && mine ? (
          <section className="wiki-box" aria-live="polite">
            <b>{mine.doing || t('Wird vorbereitet …')}</b>
            <progress max={Math.max(run!.expected, run!.used + 1)} value={run!.used} />
            <p>{t('Anfragen: {used} von höchstens {limit}', { used: run!.used, limit: run!.limit })}</p>
            <button className="btn" disabled={!working} onClick={stop}>{t('Anhalten')}</button>
          </section>
        ) : run && run.phase !== 'review' ? (
          <section className="wiki-box">
            <b>{t('Angehalten')}</b>
            {mine?.error && <AiProblem message={mine.error} />}
            <p>{run.phase === 'read' ? t('Noch zu lesen: {n}', { n: sourcesLabel(run.queue.length) }) : t('Noch zu schreiben: {n}', { n: pagesLabel(run.write.length) })}. {t('Was fertig ist, bleibt gespeichert.')}</p>
            {ai && <p>{t('Beim Fortsetzen geht weiterer Text an {provider}.', { provider: local ? `${provider} (${t('auf diesem Computer')})` : `${provider} (${host})` })}{run.used >= run.limit && ' ' + t('Es können bis zu {n} weitere Anfragen werden.', { n: Math.max(5, Math.ceil(run.limit / 2)) })}</p>}
            <div className="set-row">
              <button className="btn primary" disabled={!ai || busyElsewhere} onClick={proceed}>{t('Fortsetzen')}</button>
              {run.proposed.length > 0 && (
                <button className="btn" onClick={() => saveRun(cutShort(run))}>{t('Bisherige Vorschläge ansehen')}</button>
              )}
              <button className="btn ghost" onClick={() => confirm(t('Den angefangenen Stand verwerfen? Deine Seiten bleiben, wie sie sind.')) && saveRun(null)}>{t('Verwerfen')}</button>
            </div>
            {!ai && <NoAi onSettings={onSettings} />}
          </section>
        ) : run ? (
          <ReviewPages wiki={wiki} run={run} notes={tree.notes} onReload={load} onChanged={onChanged} onOpenNote={onOpenNote} onDone={() => { clearJob(); void load() }} />
        ) : (
          <section className="wiki-box">
            <div className="wiki-sources">
              <p>
                <b>{scopeLabel(wiki.scope, tree, pdfs)}</b>
                <span>
                  {[
                    sourcesLabel(sources.length - plan.skipped.length),
                    wiki.state && fresh > 0 && t('{n} neu', { n: fresh }),
                    wiki.state && plan.read.length > fresh && t('{n} geändert', { n: plan.read.length - fresh }),
                    plan.gone.length > 0 && t('{n} nicht mehr dabei', { n: plan.gone.length }),
                  ].filter(Boolean).join(', ')}
                </span>
              </p>
              {!phone && <button className="btn small" onClick={() => setPicking(true)}>{t('Quellen ändern')}</button>}
            </div>
            {plan.skipped.length > 0 && (
              <details className="wiki-more"><summary>{plan.skipped.length === 1 ? t('1 PDF hat keinen lesbaren Text') : t('{n} PDFs haben keinen lesbaren Text', { n: plan.skipped.length })}</summary><p>{plan.skipped.map((s) => s.title).join(', ')}</p></details>
            )}
            {!ai ? <NoAi onSettings={onSettings} /> : !confirming ? (
              nothing ? <p>{sources.length ? t('Das Wiki ist auf dem neuesten Stand.') : t('Hier gibt es noch keine Quellen mit Text.')}</p>
              : <button className="btn primary" disabled={busyElsewhere} onClick={() => setConfirming(true)}>{wiki.state ? t('Wiki aktualisieren …') : t('Wiki erstellen …')}</button>
            ) : (
              <div className="wiki-confirm">
                <h2>{t('Das wird gesendet')}</h2>
                <dl>
                  <dt>{t('An')}</dt><dd>{provider}{provider !== host && ` (${local ? t('auf diesem Computer') : host})`}, {target!.model}</dd>
                  <dt>{t('Text')}</dt><dd>{t('{n} Zeichen aus {sources} (ungefähr {tokens} Tokens)', { n: number(plan.chars), sources: sourcesLabel(plan.read.length), tokens: number(Math.ceil(plan.chars / 3.5 / 100) * 100) })}</dd>
                  <dt>{t('Anfragen')}</dt><dd>{plan.low === plan.high ? t('ungefähr {n}', { n: plan.low }) : t('ungefähr {low} bis {high}', { low: plan.low, high: plan.high })}, {t('nach {n} fragt Synapse nach', { n: plan.limit })}</dd>
                </dl>
                <details className="wiki-more">
                  <summary>{t('Welche Quellen?')}</summary>
                  <ul>{plan.read.map((s) => <li key={s.key}><Icon name={s.kind === 'pdf' ? 'text' : 'note'} /> <span>{s.title || t('Ohne Titel')}</span> <small>{t('{n} Zeichen', { n: number(s.chars) })}</small></li>)}</ul>
                </details>
                <p>{t('Die KI macht Vorschläge. Geschrieben wird nur, was du annimmst.')}</p>
                <div className="set-row">
                  <button className="btn primary" autoFocus onClick={() => begin(newRun(wiki, plan))}>{t('Senden und Vorschläge machen')}</button>
                  <button className="btn ghost" onClick={() => setConfirming(false)}>{t('Abbrechen')}</button>
                </div>
              </div>
            )}
          </section>
        )}
        {busyElsewhere && <p className="muted">{t('Gerade wird an einem anderen Wiki gearbeitet.')}</p>}
        {picking && (
          <SourcePicker
            heading={t('Quellen für das Wiki')} tree={tree} pdfs={pdfs} reading={reading} scope={wiki.scope}
            onChange={(scope) => { setWiki({ ...wiki, scope }); void wikiApi.update(id, { scope }).then(load).catch((e) => setError((e as Error).message)) }}
            onAddPdf={async (files) => { for (const f of files) await addPdf(f); await loadPdfs() }}
            onClose={() => setPicking(false)}
          />
        )}

        {pages.length > 0 && (
          <section className="brain-section">
            <div className="brain-title"><h2>{t('Seiten')}</h2></div>
            <ul className="brain-list">
              {[...pages].sort((a, b) => Number(b.key === INDEX) - Number(a.key === INDEX) || a.title!.localeCompare(b.title!)).map((p) => (
                <li key={p.key}>
                  <button className="brain-name" onClick={() => onOpenNote(p.note_id!)}>
                    <Icon name={p.key === INDEX ? 'book' : 'note'} /> <span>{p.title}</span>
                    {p.edited && p.key !== INDEX && <small>{t('von dir bearbeitet')}</small>}
                  </button>
                </li>
              ))}
            </ul>
          </section>
        )}
        {index && (
          <details className="wiki-tools">
            <summary>{t('Mit anderen KI-Programmen nutzen')}</summary>
            <p className="muted">{t('Gib einem verbundenen Programm (MCP) diesen Satz mit:')}</p>
            <p className="wiki-hint"><span>{hint(wiki)}</span> <CopyButton text={() => hint(wiki)} /></p>
          </details>
        )}
        {!phone && <p className="brain-foot"><button className="link-btn" disabled={working} onClick={forget}>{t('Nicht mehr als Wiki führen')}</button></p>}
      </div>
    </div>
  )
}

const hint = (wiki: Wiki) => t('Lies in Synapse zuerst die Notiz „{title}“ und folge von dort den Links.', { title: indexTitle(wiki) })

function NoAi({ onSettings }: { onSettings: () => void }) {
  return <p>{t('Dafür brauchst du eine eingerichtete KI.')} <button className="link-btn" onClick={onSettings}>{t('Einstellungen')}</button></p>
}

function hostOf(url: string) {
  try {
    return new URL(url).hostname
  } catch {
    return url
  }
}

/** Ends the work here: what was not reached keeps its old page and is offered again next time. */
function cutShort(run: Run): Run {
  const r = structuredClone(run)
  for (const key of r.write) {
    if (!r.state.topics[key]) continue
    // without a text of the AI the topic counts as not written yet
    delete r.state.topics[key].raw
  }
  r.write = []
  r.queue = []
  r.phase = 'review'
  r.problems.push(t('Es wurde vorher angehalten. Der Rest wird beim nächsten Mal wieder angeboten.'))
  return r
}
