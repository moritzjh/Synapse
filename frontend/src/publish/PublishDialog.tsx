import { useEffect, useMemo, useRef, useState } from 'react'
import { api, titleOf, type NoteSummary } from '../api'
import { getSession } from '../auth'
import { Icon } from '../components/Icons'
import { Dialog } from '../history/shared'
import { t } from '../i18n'
import { shareApi, type Share, type Shares } from './api'
import LinkPanel from './LinkPanel'
import { contentsOf, pageOf, renderPage, renderSite, saveFile, slug, zipSite, type Page } from './site'

type Way = 'file' | 'site' | 'link'

const names = (notes: { title: string }[]) => notes.slice(0, 12).map((n) => t('„{title}“', { title: titleOf(n.title) })).join(', ') + (notes.length > 12 ? ' …' : '')

/** Makes a page of a note: a file, a small site, or a link. Shows first what others will be able to read. */
export default function PublishDialog({ noteId, notes, onClose }: { noteId: number; notes: NoteSummary[]; onClose: () => void }) {
  const [way, setWay] = useState<Way>('file')
  const [page, setPage] = useState<Page | null>(null)
  const [others, setOthers] = useState<Page[]>([])
  const [chosen, setChosen] = useState<Set<number>>(new Set())
  const [cards, setCards] = useState(true)
  const [indexed, setIndexed] = useState(false)
  const [html, setHtml] = useState<Record<string, string> | null>(null)
  const [shown, setShown] = useState('index.html')
  const [shares, setShares] = useState<Shares | 'elsewhere' | null>(null)
  const [message, setMessage] = useState<string | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)
  const notesRef = useRef(notes)

  useEffect(() => {
    api.getNote(noteId).then((n) => setPage(pageOf(n))).catch(() => setError(t('Diese Notiz konnte nicht geladen werden.')))
    getSession()
      .then((s) => (s.manage ? shareApi.get().then(setShares) : setShares('elsewhere')))
      .catch(() => setShares('elsewhere'))
  }, [noteId])

  const contents = useMemo(() => page && contentsOf(page, notesRef.current), [page])
  const hasCards = useMemo(() => !!page && /(>>|::|\{\{|occlusions":\[)/.test(page.note.content), [page])
  const linked = contents?.linked

  useEffect(() => setChosen(new Set(linked?.map((n) => n.id))), [linked])
  useEffect(() => {
    if (way !== 'site' || !linked) return
    let gone = false
    Promise.all(linked.map((n) => api.getNote(n.id).then(pageOf))).then((p) => !gone && setOthers(p)).catch(() => setError(t('Eine verlinkte Notiz konnte nicht geladen werden.')))
    return () => void (gone = true)
  }, [way, linked])

  // Always the finished pages: what is shown is what gets saved or shared.
  useEffect(() => {
    if (!page || (way === 'site' && linked?.length !== others.length)) return
    let gone = false
    setHtml(null)
    const options = { cards, indexed: way !== 'link' && indexed }
    const job = way === 'site' ? renderSite([page, ...others.filter((p) => chosen.has(p.note.id))], options) : renderPage(page, options).then((h) => ({ 'index.html': h }))
    job.then((h) => !gone && setHtml(h)).catch(() => !gone && setError(t('Die Seite konnte nicht erstellt werden.')))
    return () => void (gone = true)
  }, [page, others, chosen, cards, indexed, way, linked])

  const pick = (next: Way) => {
    setWay(next)
    setShown('index.html')
    setMessage(null)
    setError(null)
  }

  const save = async () => {
    if (!html || !page) return
    setBusy(true)
    setError(null)
    const desktop = shares !== 'elsewhere' && shares?.missing === 'desktop'
    const name = slug(page.note.title)
    try {
      const path = way === 'site' ? await saveFile(`${name}.zip`, zipSite(html), desktop) : await saveFile(`${name}.html`, html['index.html'], desktop)
      setMessage(path ? t('Gespeichert: {path}', { path }) : t('Gespeichert. Die Datei liegt bei deinen Downloads.'))
    } catch (e) {
      setError((e as Error).message)
    } finally {
      setBusy(false)
    }
  }

  const share = shares && shares !== 'elsewhere' ? shares.pages.find((s) => s.note_id === noteId) ?? null : null
  const setShare = (next: Share | null) =>
    setShares((s) => (s && s !== 'elsewhere' ? { ...s, pages: [...s.pages.filter((p) => p.note_id !== noteId), ...(next ? [next] : [])] } : s))
  const unread = linked?.filter((n) => way !== 'site' || !chosen.has(n.id)) ?? []
  const included = linked?.filter((n) => way === 'site' && chosen.has(n.id)) ?? []
  const files = Object.keys(html ?? {})

  return (
    <Dialog label={t('Notiz veröffentlichen')} onClose={onClose}>
      <header>
        <h2>{t('Notiz veröffentlichen')}</h2>
        <button className="icon-btn" title={t('Schließen')} onClick={onClose}><Icon name="x" /></button>
      </header>
      <div className="pub-body">
        <div className="pub-side">
          <div className="seg pub-ways" role="tablist">
            {([['file', t('Datei')], ['site', t('Website')], ['link', t('Per Link')]] as const).map(([k, label]) => (
              <button key={k} role="tab" aria-selected={way === k} className={way === k ? 'on' : ''} onClick={() => pick(k)}>{label}</button>
            ))}
          </div>
          <p className="muted small">
            {way === 'file' && t('Eine einzelne Datei, die jeder Browser öffnet, auch ohne Internet. Du kannst sie verschicken oder ausdrucken.')}
            {way === 'site' && t('Diese Notiz und verlinkte Notizen als kleine Website in einer ZIP-Datei. Entpackt läuft sie bei jedem Webspace, zum Beispiel kostenlos bei GitHub Pages.')}
            {way === 'link' && t('Eine Adresse auf deinem Synapse-Server, unter der andere diese Seite lesen können. Ändern können sie nichts.')}
          </p>

          {contents && (
            <div className="pub-what">
              <h3>{t('Das können andere lesen')}</h3>
              <ul>
                <li className="yes">
                  {t('„{title}“', { title: titleOf(page!.note.title) })}
                  {contents.images > 0 && (contents.images === 1 ? ` ${t('mit 1 Bild')}` : ` ${t('mit {n} Bildern', { n: contents.images })}`)}
                </li>
                {included.length > 0 && <li className="yes">{names(included)}</li>}
              </ul>
              {(unread.length > 0 || contents.files > 0 || contents.remote > 0) && <h3>{t('Das nicht')}</h3>}
              <ul>
                {unread.length > 0 && <li className="no">{t('Verlinkte Notizen: {names}. Im Text stehen nur die Worte des Links.', { names: names(unread) })}</li>}
                {contents.files > 0 && <li className="no">{contents.files === 1 ? t('1 PDF oder andere Datei, auf die die Notiz verweist') : t('{n} PDFs oder andere Dateien, auf die die Notiz verweist', { n: contents.files })}</li>}
                {contents.remote > 0 && <li className="no">{contents.remote === 1 ? t('1 Bild, das auf einer anderen Website liegt. Es wird als Link gezeigt.') : t('{n} Bilder, die auf anderen Websites liegen. Sie werden als Link gezeigt.', { n: contents.remote })}</li>}
              </ul>
            </div>
          )}

          {way === 'site' && !!linked?.length && (
            <fieldset className="pub-pick">
              <legend>{t('Verlinkte Notizen mitnehmen')}</legend>
              {linked.map((n) => (
                <label key={n.id} className="set-check">
                  <input
                    type="checkbox"
                    checked={chosen.has(n.id)}
                    onChange={() => {
                      setChosen((c) => new Set(c.has(n.id) ? [...c].filter((x) => x !== n.id) : [...c, n.id]))
                      setShown('index.html')
                    }}
                  />
                  <span>{titleOf(n.title)}</span>
                </label>
              ))}
            </fieldset>
          )}
          {hasCards && (
            <label className="set-check">
              <input type="checkbox" checked={cards} onChange={(e) => setCards(e.target.checked)} />
              {t('Karteikarten als Fragen zum Aufklappen')}
            </label>
          )}
          {way !== 'link' && (
            <label className="set-check">
              <input type="checkbox" checked={indexed} onChange={(e) => setIndexed(e.target.checked)} />
              {t('Suchmaschinen dürfen die Seite finden')}
            </label>
          )}

          {way === 'link' ? (
            <LinkPanel shares={shares} share={share} page={page} html={html?.['index.html'] ?? null} onShares={setShares} onShare={setShare} />
          ) : (
            <div className="set-row">
              <button className="btn primary" disabled={!html || busy} onClick={save}>
                <Icon name="import" /> {!html ? t('Wird erstellt…') : way === 'site' ? t('ZIP speichern') : t('Datei speichern')}
              </button>
            </div>
          )}
          {message && <p className="pub-ok" role="status">✓ {message}</p>}
          {error && <p className="error-text" role="alert">{error}</p>}
        </div>

        <div className="pub-preview">
          <div className="pub-preview-head">
            <span>{t('Vorschau')}</span>
            {files.length > 1 && (
              <select className="text-input" aria-label={t('Seite')} value={shown} onChange={(e) => setShown(e.target.value)}>
                {files.map((f) => <option key={f}>{f}</option>)}
              </select>
            )}
          </div>
          {/* an empty sandbox: the page can do nothing but be looked at */}
          {html ? <iframe title={t('Vorschau')} sandbox="" srcDoc={html[shown] ?? html['index.html']} /> : <div className="pub-wait muted">{!error && t('Wird erstellt…')}</div>}
        </div>
      </div>
    </Dialog>
  )
}
