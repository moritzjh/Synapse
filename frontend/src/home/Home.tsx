import { useEffect, useRef, useState } from 'react'
import { cardApi, request, titleOf, type Exam, type Note, type NoteSummary, type ReviewStats } from '../api'
import { openPdf } from '../ask/PdfViewer'
import { readNewPdfs } from '../ask/pdfText'
import { Icon, type IconName } from '../components/Icons'
import { recentNotes } from '../components/search'
import { uploadImage } from '../editor/upload'
import { locale, t } from '../i18n'
import { example } from './example'

interface Props {
  notes: NoteSummary[]
  exams: Exam[]
  onOpenNote: (id: number) => void
  onCreateNote: () => void
  onStudy: (exam?: number) => void
  onExams: () => void
  onImport: () => void
  onChanged: () => Promise<void>
}

const DAY = 86_400_000
const PDF_FOLDER = 'PDFs'
const addNote = (title: string, markdown: string, folder = '') => request<Note>('/notes', { method: 'POST', body: JSON.stringify({ title, markdown, folder }) })

/** The first page: where to begin, and later what is due and what was open last. */
export default function Home({ notes, exams, onOpenNote, onCreateNote, onStudy, onExams, onImport, onChanged }: Props) {
  const [stats, setStats] = useState<ReviewStats | null>(null)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const file = useRef<HTMLInputElement>(null)
  const empty = notes.length === 0

  useEffect(() => {
    cardApi.stats().then(setStats).catch(() => {})
  }, [notes])

  const run = async (action: () => Promise<void>) => {
    setBusy(true)
    setError(null)
    try {
      await action()
    } catch {
      setError(t('Das hat nicht geklappt. Bitte versuche es noch einmal.'))
    } finally {
      setBusy(false)
    }
  }
  const tryExample = () => run(async () => {
    const n = await addNote(example.title, example.markdown)
    await onChanged()
    onOpenNote(n.id)
  })
  // The PDF gets a note of its own: there it is found again, and there is room to write.
  const addPdf = (f: File) => run(async () => {
    const title = f.name.replace(/\.pdf$/i, '')
    const url = await uploadImage(new File([f], f.name.replace(/[^\w.-]+/g, '_'), { type: 'application/pdf' }))
    const n = await addNote(title, `[${f.name.replace(/[[\]\\]/g, '')}](${url})\n`, PDF_FOLDER)
    void readNewPdfs().catch(() => {}) // so questions find it
    await onChanged()
    onOpenNote(n.id)
    openPdf({ url, title })
  })

  const pdfInput = (
    <input ref={file} type="file" accept="application/pdf,.pdf" hidden onChange={(e) => {
      const f = e.target.files?.[0]
      e.target.value = ''
      if (f) void addPdf(f)
    }} />
  )
  const pickPdf = () => file.current?.click()

  if (empty) {
    const way = (icon: IconName, title: string, text: string, run: () => void) => (
      <button className="home-way" disabled={busy} onClick={run}>
        <span className="home-mark"><Icon name={icon} /></span>
        <span><b>{title}</b><span>{text}</span></span>
      </button>
    )
    return (
      <div className="scroll">
        <div className="page home">
          <h1>{t('Womit möchtest du anfangen?')}</h1>
          <p className="home-lead">{t('Schreibe Notizen und lerne sie mit Karteikarten. Alles bleibt auf deinem Computer.')}</p>
          <div className="home-ways">
            {way('cards', t('Beispiel ansehen'), t('Eine kurze Notiz mit ein paar Karten. In zwei Minuten kennst du das Wichtigste.'), tryExample)}
            {way('text', t('PDF öffnen'), t('Skript oder Folien lesen, Stellen markieren und Karten daraus machen.'), pickPdf)}
            {way('import', t('Notizen mitbringen'), t('Aus Anki, Quizlet, Notion, Obsidian, RemNote oder Word.'), onImport)}
            {way('plus', t('Leere Notiz'), t('Gleich losschreiben.'), onCreateNote)}
          </div>
          {error && <p className="error-text" role="alert">{error}</p>}
          {pdfInput}
        </div>
      </div>
    )
  }

  const waiting = stats ? stats.due + stats.new : 0
  const next = exams.filter((e) => e.date > Date.now() - DAY).sort((a, b) => a.date - b.date)[0]
  const days = next ? Math.max(0, Math.ceil((next.date - Date.now()) / DAY)) : 0
  const byId = new Map(notes.map((n) => [n.id, n]))
  const opened = recentNotes().flatMap((id) => byId.get(id) ?? [])
  const changed = [...notes].sort((a, b) => b.updated_at - a.updated_at).filter((n) => !opened.includes(n))
  const recent = [...opened, ...changed].slice(0, 6)

  return (
    <div className="scroll">
      <div className="page home">
        <h1>{new Date().toLocaleDateString(locale, { weekday: 'long', day: 'numeric', month: 'long' })}</h1>
        {stats && (
          <section className="home-study">
            {stats.total === 0 ? (
              <div>
                <b>{t('Noch keine Karteikarten')}</b>
                <p>{t('Schreibe in einer Notiz')} <code>{t('Frage >> Antwort')}</code>{t(', schon kannst du sie lernen.')}</p>
              </div>
            ) : waiting > 0 ? (
              <div>
                <b>{waiting === 1 ? t('1 Karte wartet') : t('{n} Karten warten', { n: waiting })}</b>
                <p>{t('{due} zum Wiederholen, {new} neu', { due: stats.due, new: stats.new })}{stats.reviewed_today > 0 && ` · ${t('heute schon {n} gelernt', { n: stats.reviewed_today })}`}</p>
              </div>
            ) : (
              <div>
                <b>{t('Für heute ist alles gelernt')}</b>
                {stats.reviewed_today > 0 && <p>{stats.reviewed_today === 1 ? t('1 Karte gelernt') : t('{n} Karten gelernt', { n: stats.reviewed_today })}</p>}
              </div>
            )}
            {waiting > 0 && <button className="btn primary big" onClick={() => onStudy()}>{t('Jetzt lernen')}</button>}
            {stats.total === 0 && <button className="btn" disabled={busy} onClick={tryExample}>{t('Beispiel ansehen')}</button>}
          </section>
        )}
        {next && (
          <button className="home-exam" onClick={onExams}>
            <Icon name="calendar" /> <b>{next.name}</b>
            <span>{days === 0 ? t('heute') : days === 1 ? t('morgen') : t('in {n} Tagen', { n: days })}</span>
          </button>
        )}
        <h2>{t('Weitermachen')}</h2>
        <ul className="home-notes">
          {recent.map((n) => (
            <li key={n.id}>
              <button onClick={() => onOpenNote(n.id)}>
                <Icon name="note" /> <span className="home-title">{titleOf(n.title)}</span>
                <span className="home-folder">{n.path.split('/').slice(0, -1).join(' / ')}</span>
              </button>
            </li>
          ))}
        </ul>
        <div className="set-row">
          <button className="btn" onClick={onCreateNote}><Icon name="plus" /> {t('Neue Notiz')}</button>
          <button className="btn" disabled={busy} onClick={pickPdf}><Icon name="text" /> {busy ? t('Einen Moment…') : t('PDF öffnen')}</button>
        </div>
        {error && <p className="error-text" role="alert">{error}</p>}
        {pdfInput}
      </div>
    </div>
  )
}
