import { usePhone } from '../useMedia'
import { useBack } from '../back'
import { useEffect, useMemo, useRef, useState } from 'react'
import { api } from '../api'
import { Icon } from '../components/Icons'
import { readNewPdfs } from '../ask/pdfText'
import { locale, t } from '../i18n'
import { APPS, lastImport, listPlan, makePlans, rememberImport, runPlans, undoImport, type LastImport, type PickedFile, type Plan, type Result } from './plan'
import { parseCards, type Separator } from './table'
import { useDialog } from '../components/useDialog'

/** Where to find the file in the other app. */
const HOW: [string, string][] = [
  ['Anki', 'Datei → Exportieren → Format .apkg. Setze das Häkchen bei der Lernplanung, dann machst du genau dort weiter, wo du warst.'],
  ['Quizlet', 'Eigenes Lernset öffnen → ••• → Exportieren → Text kopieren. Dann hier „Karten einfügen“ wählen.'],
  ['Notion', '••• oben rechts → Exportieren → Format „Markdown & CSV“ mit Unterseiten. Die .zip-Datei so lassen, wie sie ist.'],
  ['Obsidian', 'Den Ordner mit deinen Notizen hierher ziehen. Du kannst ihn auch direkt als Notizordner öffnen: Einstellungen → Allgemein.'],
  ['RemNote', 'Dokument oder Ordner → ••• → Exportieren → „RemNote (.rem)“.'],
  ['Word', 'Die .docx-Datei hierher ziehen. Eine alte .doc-Datei vorher in Word als .docx speichern.'],
  ['Excel', 'Speichern unter → CSV. Erste Spalte Frage, zweite Spalte Antwort. Andere Tabellen kommen als Tabelle an.'],
  ['PDF', 'Skripte und Folien werden zu Text. Eingescannte Seiten ohne Text lassen sich so nicht lesen.'],
  ['Andere Apps', 'Bear, Logseq, Joplin und viele andere können Markdown (.md) exportieren. Einzelne Dateien, ein Ordner oder eine .zip-Datei gehen.'],
]

const count = (n: number) => n.toLocaleString(locale)
const notesText = (n: number) => (n === 1 ? t('1 Notiz') : t('{n} Notizen', { n: count(n) }))
const cardsText = (n: number) => (n === 1 ? t('1 Karte') : t('{n} Karten', { n: count(n) }))

/** Everything that was dropped, also what is inside of folders. */
async function dropped(data: DataTransfer): Promise<PickedFile[]> {
  // has to be asked for before the first await, the list is empty afterwards
  const entries = [...data.items].map((i) => i.webkitGetAsEntry?.()).filter((e): e is FileSystemEntry => !!e)
  if (!entries.length) return [...data.files].map((file) => ({ path: file.name, file }))
  const out: PickedFile[] = []
  const walk = async (e: FileSystemEntry): Promise<void> => {
    if (e.isFile) {
      const file = await new Promise<File>((ok, no) => (e as FileSystemFileEntry).file(ok, no))
      out.push({ path: e.fullPath.replace(/^\//, ''), file })
    } else if (e.isDirectory) {
      const reader = (e as FileSystemDirectoryEntry).createReader()
      for (;;) {
        // comes in portions
        const some = await new Promise<FileSystemEntry[]>((ok, no) => reader.readEntries(ok, no))
        if (!some.length) break
        for (const x of some) await walk(x)
      }
    }
  }
  for (const e of entries) await walk(e)
  return out
}
const picked = (list: FileList): PickedFile[] => [...list].map((file) => ({ path: file.webkitRelativePath || file.name, file }))

interface Props {
  onClose: () => void
  onDone: (folder: string) => void
}

type Phase =
  | { step: 'pick' }
  | { step: 'paste' }
  | { step: 'check'; plans: Plan[]; unknown: string[]; failed: string[]; folders: string[] }
  | { step: 'work'; label: string; done: number; total: number; stoppable?: boolean }
  | { step: 'done'; result: Result }
  | { step: 'undone'; notes: number }
  | { step: 'error'; message: string }

export default function ImportHub({ onClose, onDone }: Props) {
  const [phase, setPhase] = useState<Phase>({ step: 'pick' })
  const [last, setLast] = useState<LastImport | null>(lastImport)
  const [over, setOver] = useState(false)
  const stop = useRef<AbortController | null>(null)
  const busy = phase.step === 'work'
  const phone = usePhone()
  useBack(() => !busy && (phase.step === 'paste' || phase.step === 'check' || phase.step === 'error' ? setPhase({ step: 'pick' }) : onClose()))

  const dialogBox = useDialog()
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && !busy && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [busy, onClose])
  // closing the window in the middle would leave half of it behind
  useEffect(() => {
    if (!busy) return
    const ask = (e: BeforeUnloadEvent) => e.preventDefault()
    window.addEventListener('beforeunload', ask)
    return () => window.removeEventListener('beforeunload', ask)
  }, [busy])

  const guarded = async (action: () => Promise<void>) => {
    try {
      await action()
    } catch (e) {
      setPhase({ step: 'error', message: (e as Error).message })
    }
  }
  const check = (plans: Plan[], unknown: string[] = [], failed: string[] = []) =>
    api.tree().then((x) => setPhase({ step: 'check', plans, unknown, failed, folders: x.folders }))
  const look = (files: Promise<PickedFile[]> | PickedFile[]) => guarded(async () => {
    const label = (l: string) => setPhase({ step: 'work', label: l, done: 0, total: 0 })
    label(t('Lese Dateien…'))
    const list = await files
    if (!list.length) return setPhase({ step: 'pick' })
    const { plans, unknown, failed } = await makePlans(list, label)
    if (!plans.length) throw new Error([t('Darin hat Synapse nichts gefunden, das es übernehmen kann.'), ...failed, ...unknown].slice(0, 6).join('\n'))
    await check(plans.map((p) => (p.kind === 'pdf' ? { ...p, keepPdf: true } : p)), unknown, failed)
  })
  const run = (plans: Plan[]) => guarded(async () => {
    stop.current = new AbortController()
    setPhase({ step: 'work', label: t('Beginne…'), done: 0, total: 0, stoppable: true })
    const result = await runPlans(plans, (label, done, total) => setPhase({ step: 'work', label, done, total, stoppable: true }), stop.current.signal)
    if (plans.some((p) => p.keepPdf)) void readNewPdfs().catch(() => {}) // so questions find the original, too
    if (result.made.length) {
      const now = { at: Date.now(), made: result.made, folders: result.folders }
      rememberImport(now)
      setLast(now)
    }
    setPhase({ step: 'done', result })
  })
  const undo = () => guarded(async () => {
    if (!last || !confirm(t('{notes} aus dem letzten Import in den Papierkorb legen? Was du seitdem darin geändert oder gelernt hast, verschwindet mit.', { notes: notesText(last.made.length) }))) return
    await undoImport(last, (done, total) => setPhase({ step: 'work', label: t('Mache den Import rückgängig…'), done, total }))
    setLast(null)
    setPhase({ step: 'undone', notes: last.made.length })
  })

  const title = phase.step === 'paste' ? t('Karten einfügen') : phase.step === 'check' ? t('Das hat Synapse gefunden') : t('Importieren')
  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && !busy && phase.step !== 'paste' && onClose()}>
      <div className="modal import-modal" ref={dialogBox} role="dialog" aria-modal="true" aria-label={title}>
        <header>
          <h2>
            {(phase.step === 'paste' || phase.step === 'check') && <button className="icon-btn" onClick={() => setPhase({ step: 'pick' })} title={t('Zurück')}><Icon name="back" /></button>}
            {title}
          </h2>
          {!busy && <button className="icon-btn" onClick={onClose} title={t('Schließen')}><Icon name="x" /></button>}
        </header>

        {phase.step === 'pick' && (
          <>
            <label
              className={`dropzone ${over ? 'over' : ''}`}
              onDragOver={(e) => {
                e.preventDefault()
                setOver(true)
              }}
              onDragLeave={() => setOver(false)}
              onDrop={(e) => {
                e.preventDefault()
                setOver(false)
                void look(dropped(e.dataTransfer))
              }}
            >
              <Icon name="import" />
              <b>{phone ? t('Dateien auswählen') : t('Dateien oder Ordner hierher ziehen')}</b>
              <span>{phone ? t('Zum Beispiel aus Anki, Notion oder Word') : t('oder klicken und auswählen')}</span>
              <input type="file" multiple className="visually-hidden" onChange={(e) => e.target.files && void look(picked(e.target.files))} autoFocus />
            </label>
            <div className="import-ways">
              {!phone && <label className="btn folder-pick">
                <Icon name="folder" /> {t('Ordner wählen')}
                <input
                  type="file"
                  className="visually-hidden"
                  // @ts-expect-error non-standard but supported by all browsers
                  webkitdirectory=""
                  onChange={(e) => e.target.files && void look(picked(e.target.files))}
                />
              </label>}
              <button className="btn" onClick={() => setPhase({ step: 'paste' })}><Icon name="cards" /> {t('Karten einfügen')}</button>
            </div>
            <details className="import-how-all">
            <summary className="import-how-title">{t('So bekommst du die Datei')}</summary>
            <div className="import-how">
              {HOW.map(([name, text]) => (
                <details key={name} name="import-how">
                  <summary>{t(name)}</summary>
                  <p>{t(text)}</p>
                </details>
              ))}
            </div>
            </details>
            {last && (
              <p className="import-last">
                {t('Letzter Import: {notes}, {date}', { notes: notesText(last.made.length), date: new Date(last.at).toLocaleDateString(locale, { day: 'numeric', month: 'long' }) })}
                <button className="btn ghost small" onClick={undo}>{t('Rückgängig machen')}</button>
              </p>
            )}
          </>
        )}

        {phase.step === 'paste' && <Paste onCards={(plan) => void guarded(() => check([plan]))} />}

        {phase.step === 'check' && <Check phase={phase} onRun={run} />}

        {phase.step === 'work' && (
          <div className="import-progress">
            <span>{phase.label}</span>
            <div className="study-bar"><div style={{ width: `${(phase.done / Math.max(1, phase.total)) * 100}%` }} /></div>
            <div className="import-progress-foot">
              <span className="muted">{phase.total > 0 && `${count(phase.done)} / ${count(phase.total)}`}</span>
              {phase.stoppable && <button className="btn ghost small" onClick={() => stop.current?.abort()}>{t('Anhalten')}</button>}
            </div>
          </div>
        )}

        {phase.step === 'done' && (
          <div className="import-result">
            <p>
              <b>{phase.result.stopped ? t('Angehalten. {notes} sind schon da', { notes: notesText(phase.result.made.length) }) : t('{notes} importiert', { notes: notesText(phase.result.made.length) })}</b>
              {phase.result.cards > 0 && <>{t(', mit')} {cardsText(phase.result.cards)}</>}.
              {phase.result.known > 0 && <><br />{phase.result.known === 1 ? t('1 Karte behält ihren Lernstand.') : t('{n} Karten behalten ihren Lernstand.', { n: count(phase.result.known) })}</>}
              {phase.result.skipped > 0 && <span className="muted"><br />{t('{n} andere Dateien übersprungen.', { n: count(phase.result.skipped) })}</span>}
            </p>
            {phase.result.failed.length > 0 && <Problems title={t('{n} fehlgeschlagen', { n: phase.result.failed.length })} list={phase.result.failed} />}
            <div className="set-row">
              {phase.result.made.length > 0 && <button className="btn primary" onClick={() => onDone(phase.result.folder)}>{t('Ansehen')}</button>}
              {phase.result.made.length > 0 && last && <button className="btn" onClick={undo}>{t('Rückgängig machen')}</button>}
              <button className="btn ghost" onClick={() => setPhase({ step: 'pick' })}>{t('Noch etwas importieren')}</button>
            </div>
          </div>
        )}

        {phase.step === 'undone' && (
          <div className="import-result">
            <p>{t('Der Import ist rückgängig gemacht. Die Notizen liegen im Papierkorb.')}</p>
            <button className="btn" onClick={onClose}>{t('Fertig')}</button>
          </div>
        )}

        {phase.step === 'error' && (
          <div className="import-result">
            <p className="error-text import-error" role="alert">{phase.message}</p>
            <button className="btn" onClick={() => setPhase({ step: 'pick' })}>{t('Andere Datei wählen')}</button>
          </div>
        )}
      </div>
    </div>
  )
}

function Problems({ title, list }: { title: string; list: string[] }) {
  return (
    <details className="import-failed">
      <summary>{title}</summary>
      <ul>{list.slice(0, 200).map((f, i) => <li key={i}>{f}</li>)}</ul>
    </details>
  )
}

/** What will happen, before anything happens. */
function Check({ phase, onRun }: { phase: Extract<Phase, { step: 'check' }>; onRun: (plans: Plan[]) => void }) {
  const [plans, setPlans] = useState(phase.plans)
  const set = (i: number, change: Partial<Plan>) => setPlans(plans.map((p, k) => (k === i ? { ...p, ...change } : p)))
  const notes = plans.reduce((n, p) => n + p.notes.length, 0)
  return (
    <>
      <ul className="import-plans">
        {plans.map((p, i) => {
          const names = p.notes.slice(0, 4).map((n) => n.title)
          return (
            <li key={p.kind}>
              <b>{APPS[p.kind].name}</b>
              <span>{p.cards !== undefined ? t('{cards} in {notes}', { cards: cardsText(p.cards), notes: notesText(p.notes.length) }) : notesText(p.notes.length)}</span>
              <span className="muted">{names.join(', ')}{p.notes.length > names.length && ' …'}</span>
              {p.kind === 'anki' && (
                <span className="muted">
                  {p.known > 0 ? t('{n} davon hast du schon gelernt, der Lernstand kommt mit.', { n: count(p.known) }) : t('Die Datei enthält keinen Lernstand, alle Karten beginnen neu.')}
                  {p.suspended > 0 && ` ${t('In Anki pausierte Karten werden wieder abgefragt: {n}.', { n: count(p.suspended) })}`}
                </span>
              )}
              <label className="field">
                {t('In den Ordner')}
                <input className="text-input" value={p.folder} onChange={(e) => set(i, { folder: e.target.value })} />
              </label>
              {phase.folders.includes(p.folder.trim()) && <span className="muted">{t('Den Ordner gibt es schon. Nichts wird überschrieben.')}</span>}
              {p.kind === 'pdf' && (
                <label className="check">
                  <input type="checkbox" checked={!!p.keepPdf} onChange={(e) => set(i, { keepPdf: e.target.checked })} /> {t('Original-PDF anhängen')}
                </label>
              )}
            </li>
          )
        })}
      </ul>
      {phase.failed.length > 0 && <Problems title={phase.failed.length === 1 ? t('Eine Datei konnte Synapse nicht lesen') : t('{n} Dateien konnte Synapse nicht lesen', { n: phase.failed.length })} list={phase.failed} />}
      {phase.unknown.length > 0 && <Problems title={phase.unknown.length === 1 ? t('Eine Datei kennt Synapse nicht') : t('{n} Dateien kennt Synapse nicht', { n: phase.unknown.length })} list={phase.unknown} />}
      <div className="import-go">
        <button className="btn primary" onClick={() => onRun(plans)} autoFocus>{notes === 1 ? t('1 Notiz importieren') : t('{n} Notizen importieren', { n: count(notes) })}</button>
      </div>
    </>
  )
}

const SEPARATORS: [Separator, string][] = [['auto', 'Automatisch'], ['\t', 'Tabulator'], ['-', 'Strich mit Leerzeichen'], [';', 'Semikolon'], [',', 'Komma'], [':', 'Doppelpunkt']]

/** Cards copied from Quizlet, a table or anywhere else. */
function Paste({ onCards }: { onCards: (plan: Plan) => void }) {
  const [text, setText] = useState('')
  const [title, setTitle] = useState('')
  const [separator, setSeparator] = useState<Separator>('auto')
  const [both, setBoth] = useState(false)
  const { rows } = useMemo(() => parseCards(text, separator), [text, separator])
  return (
    <div className="import-paste">
      <p className="muted">{t('Eine Karte pro Zeile: erst die Frage, dann die Antwort.')}</p>
      <textarea className="text-input" rows={8} value={text} onChange={(e) => setText(e.target.value)} placeholder={t('Zelle – kleinste Einheit des Lebens\nMitose – Teilung des Zellkerns')} autoFocus />
      <div className="import-options">
        <label className="field">
          {t('Titel der Notiz')}
          <input className="text-input" value={title} onChange={(e) => setTitle(e.target.value)} placeholder={t('Meine Karten')} />
        </label>
        <label className="field">
          {t('Zwischen Frage und Antwort steht')}
          <select className="text-input" value={separator} onChange={(e) => setSeparator(e.target.value as Separator)}>
            {SEPARATORS.map(([id, name]) => <option key={id} value={id}>{t(name)}</option>)}
          </select>
        </label>
      </div>
      <label className="check">
        <input type="checkbox" checked={both} onChange={(e) => setBoth(e.target.checked)} /> {t('Auch umgekehrt abfragen, zum Beispiel bei Vokabeln')}
      </label>
      {rows.length > 0 && (
        <table className="import-preview">
          <thead><tr><th>{t('Frage')}</th><th>{t('Antwort')}</th></tr></thead>
          <tbody>{rows.slice(0, 4).map(([a, b], i) => <tr key={i}><td>{a}</td><td>{b}</td></tr>)}</tbody>
        </table>
      )}
      {text.trim() && !rows.length && <p className="error-text" role="status">{t('Keine Karten erkannt. Wähle, was zwischen Frage und Antwort steht.')}</p>}
      <div className="import-go">
        <button className="btn primary" disabled={!rows.length} onClick={() => onCards(listPlan(rows, title.trim() || t('Meine Karten'), both))}>
          {rows.length > 0 ? t('Weiter mit {cards}', { cards: cardsText(rows.length * (both ? 2 : 1)) }) : t('Weiter')}
        </button>
      </div>
    </div>
  )
}
