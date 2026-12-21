import { useEffect, useState } from 'react'
import { Icon } from '../components/Icons'
import { readNewPdfs } from '../ask/pdfText'
import { uploadImage } from '../editor/upload'
import { t } from '../i18n'
import AnkiImport from './AnkiImport'
import type { InputFile, Source } from './convert'

type Kind = 'anki' | Source | 'pdf'

const SOURCES: { id: Kind; name: string; desc: string; folder: string }[] = [
  { id: 'anki', name: 'Anki', desc: 'Stapel als .apkg / .colpkg – Karten, Bilder, Formeln', folder: 'Anki' },
  { id: 'notion', name: 'Notion', desc: 'Export „Markdown & CSV“ als .zip – Seiten, Unterseiten, Datenbanken als Tabellen', folder: 'Notion' },
  { id: 'obsidian', name: 'Obsidian', desc: 'Vault-Ordner oder .zip – Links, Ordner und Bilder bleiben erhalten', folder: 'Obsidian' },
  { id: 'remnote', name: 'RemNote', desc: '.rem- oder Markdown-Export – Überschriften, Code und Karteikarten bleiben erhalten', folder: 'RemNote' },
  { id: 'pdf', name: 'PDF', desc: 'Skripte und Folien – Text mit Überschriften und Listen als Notiz', folder: 'PDFs' },
  { id: 'markdown', name: 'Markdown', desc: 'Beliebige .md-Dateien oder Ordner (Bear, Logseq, Joplin, …)', folder: 'Import' },
]

const HOW: Partial<Record<Kind, string>> = {
  notion: 'In Notion: ••• (oben rechts im Workspace) → Einstellungen → Workspace exportieren, Format „Markdown & CSV“, „Unterseiten einschließen“ aktivieren.',
  obsidian: 'Tipp: Du kannst einen Obsidian-Vault auch direkt als Vault öffnen (Einstellungen → Vault wechseln) statt ihn zu kopieren.',
  remnote: 'In RemNote: Dokument oder Ordner → ••• → Exportieren → „RemNote (.rem)“ (am besten) oder Markdown.',
  pdf: 'Eingescannte PDFs ohne Textebene lassen sich nicht lesen.',
}

interface Props {
  onClose: () => void
  onDone: (folder: string) => void
}

type Phase =
  | { step: 'pick' }
  | { step: 'work'; label: string; done: number; total: number }
  | { step: 'done'; notes: number; images: number; skipped: number; folder: string; failed: string[] }
  | { step: 'error'; message: string }

export default function ImportHub({ onClose, onDone }: Props) {
  const [kind, setKind] = useState<Kind | null>(null)
  if (kind === 'anki') return <AnkiImport onClose={onClose} onDone={onDone} />
  return (
    <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div className="modal import-modal" role="dialog" aria-modal="true" aria-label={t('Importieren')}>
        {kind ? <FilesImport kind={kind} onBack={() => setKind(null)} onClose={onClose} onDone={onDone} /> : <Chooser onPick={setKind} onClose={onClose} />}
      </div>
    </div>
  )
}

function Chooser({ onPick, onClose }: { onPick: (k: Kind) => void; onClose: () => void }) {
  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [onClose])
  return (
    <>
      <header>
        <h2>{t('Importieren')}</h2>
        <button className="icon-btn" onClick={onClose} title={t('Schließen')}><Icon name="x" /></button>
      </header>
      <p className="muted">{t('Woher kommen deine Notizen?')}</p>
      <div className="source-grid">
        {SOURCES.map((s) => (
          <button key={s.id} className="source-tile" onClick={() => onPick(s.id)}>
            <b>{s.name}</b>
            <span>{t(s.desc)}</span>
          </button>
        ))}
      </div>
    </>
  )
}

async function readFiles(list: FileList | File[]): Promise<InputFile[]> {
  return Promise.all(
    [...list].map(async (f) => ({
      path: (f as File & { webkitRelativePath?: string }).webkitRelativePath || f.name,
      data: new Uint8Array(await f.arrayBuffer()),
    })),
  )
}

const MIME: Record<string, string> = { png: 'image/png', jpg: 'image/jpeg', jpeg: 'image/jpeg', gif: 'image/gif', webp: 'image/webp', avif: 'image/avif' }

async function createNote(title: string, markdown: string, folder: string) {
  const res = await fetch('/api/notes', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ title, markdown, folder }) })
  if (!res.ok) throw new Error((await res.json().catch(() => ({}))).error ?? res.statusText)
}

function FilesImport({ kind, onBack, onClose, onDone }: { kind: Exclude<Kind, 'anki'>; onBack: () => void; onClose: () => void; onDone: (f: string) => void }) {
  const src = SOURCES.find((s) => s.id === kind)!
  const [root, setRoot] = useState(src.folder)
  const [keepPdf, setKeepPdf] = useState(true)
  const [phase, setPhase] = useState<Phase>({ step: 'pick' })
  const [over, setOver] = useState(false)
  const busy = phase.step === 'work'
  const isPdf = kind === 'pdf'

  useEffect(() => {
    const esc = (e: KeyboardEvent) => e.key === 'Escape' && !busy && onClose()
    window.addEventListener('keydown', esc)
    return () => window.removeEventListener('keydown', esc)
  }, [busy, onClose])

  const base = root.trim().replace(/^\/+|\/+$/g, '')
  const under = (folder: string) => [base, folder].filter(Boolean).join('/')

  const runPdf = async (files: File[]) => {
    const pdfs = files.filter((f) => /\.pdf$/i.test(f.name))
    if (!pdfs.length) throw new Error(t('Keine PDF-Datei gefunden.'))
    const { pdfToMarkdown } = await import('./pdf') // pdf.js only loads when needed
    const failed: string[] = []
    let notes = 0
    for (const [i, f] of pdfs.entries()) {
      try {
        const { markdown } = await pdfToMarkdown(await f.arrayBuffer(), (p, n) =>
          setPhase({ step: 'work', label: t('Lese {name} – Seite {p} von {n}', { name: f.name, p, n }), done: i, total: pdfs.length }),
        )
        let md = markdown
        if (keepPdf) {
          const url = await uploadImage(new File([f], f.name.replace(/[^\w.-]+/g, '_'), { type: 'application/pdf' }))
          md = `[${t('Original-PDF')}: ${f.name}](${url})\n\n${md}`
        }
        await createNote(f.name.replace(/\.pdf$/i, ''), md, base)
        notes++
      } catch (e) {
        failed.push(`${f.name}: ${(e as Error).message}`)
      }
    }
    if (keepPdf) void readNewPdfs().catch(() => {}) // so questions find the original, too
    setPhase({ step: 'done', notes, images: 0, skipped: 0, folder: base, failed })
  }

  const runFiles = async (files: File[]) => {
    setPhase({ step: 'work', label: t('Lese Dateien…'), done: 0, total: 1 })
    const { prepare } = await import('./convert')
    const input = await readFiles(files)
    const { notes, images, skipped } = prepare(kind as Source, input)
    if (!notes.length) throw new Error(t('Keine Markdown-Dateien gefunden. Bei Notion den Export als „Markdown & CSV“ wählen.'))

    // upload only the images the notes use
    const used = new Set<string>()
    for (const n of notes) for (const m of n.markdown.matchAll(/\(synapse-import:([^)]+)\)/g)) used.add(m[1])
    const urls = new Map<string, string>()
    let i = 0
    for (const path of used) {
      setPhase({ step: 'work', label: t('Lade Bilder hoch…'), done: i++, total: used.size })
      const ext = path.split('.').pop()!.toLowerCase()
      try {
        urls.set(path, await uploadImage(new File([new Uint8Array(images.get(path)!)], path.split('/').pop()!, { type: MIME[ext] ?? 'image/png' })))
      } catch {
        /* skip a broken image, keep the note */
      }
    }
    // parents before subpages, so "A.md" exists when "A/B.md" is created
    notes.sort((a, b) => a.folder.split('/').length - b.folder.split('/').length || a.folder.localeCompare(b.folder))
    const failed: string[] = []
    let done = 0
    for (const n of notes) {
      setPhase({ step: 'work', label: t('Lege Notizen an: {path}', { path: [n.folder, n.title].filter(Boolean).join(' › ') }), done, total: notes.length })
      const md = n.markdown.replace(/\(synapse-import:([^)]+)\)/g, (_m, p: string) => `(${urls.get(p) ?? p})`)
      try {
        await createNote(n.title, md, under(n.folder))
      } catch (e) {
        failed.push(`${n.title}: ${(e as Error).message}`)
      }
      done++
    }
    setPhase({ step: 'done', notes: done - failed.length, images: urls.size, skipped, folder: base, failed })
  }

  const run = async (files: File[]) => {
    if (!files.length) return
    try {
      if (isPdf) await runPdf(files)
      else await runFiles(files)
    } catch (e) {
      setPhase({ step: 'error', message: (e as Error).message })
    }
  }

  return (
    <>
      <header>
        <h2>
          {!busy && <button className="icon-btn" onClick={onBack} title={t('Zurück')}><Icon name="back" /></button>}
          {t('Aus {app} importieren', { app: src.name })}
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
              run([...e.dataTransfer.files])
            }}
          >
            <Icon name="import" />
            <b>{isPdf ? t('PDFs hierher ziehen') : t('.zip-, .rem- oder .md-Dateien hierher ziehen')}</b>
            <span>{t('oder klicken, um Dateien zu wählen')}</span>
            <input
              type="file"
              multiple
              accept={isPdf ? '.pdf,application/pdf' : '.zip,.rem,.md,.markdown,.txt,.csv,image/*'}
              className="visually-hidden"
              onChange={(e) => e.target.files && run([...e.target.files])}
              autoFocus
            />
          </label>
          {!isPdf && (
            <label className="btn ghost folder-pick">
              <Icon name="folder" /> {t('Ganzen Ordner wählen…')}
              <input
                type="file"
                className="visually-hidden"
                // @ts-expect-error non-standard but supported by all browsers
                webkitdirectory=""
                onChange={(e) => e.target.files && run([...e.target.files])}
              />
            </label>
          )}
          <div className="import-options">
            <label className="field">
              {t('Zielordner')}
              <input className="text-input" value={root} onChange={(e) => setRoot(e.target.value)} />
            </label>
            {isPdf && (
              <label className="check">
                <input type="checkbox" checked={keepPdf} onChange={(e) => setKeepPdf(e.target.checked)} /> {t('Original-PDF anhängen')}
              </label>
            )}
          </div>
          {HOW[kind] && <p className="import-notes muted">{t(HOW[kind]!)}</p>}
        </>
      )}

      {phase.step === 'work' && (
        <div className="import-progress">
          <span>{phase.label}</span>
          <div className="study-bar"><div style={{ width: `${(phase.done / Math.max(1, phase.total)) * 100}%` }} /></div>
          <span className="muted">{phase.done} / {phase.total}</span>
        </div>
      )}

      {phase.step === 'done' && (
        <div className="import-result">
          <p>
            <b>{phase.notes === 1 ? t('1 Notiz') : t('{n} Notizen', { n: phase.notes })}</b> {t('importiert')}
            {phase.images > 0 && (phase.images === 1 ? t(', mit 1 Bild') : t(', mit {n} Bildern', { n: phase.images }))}.
            {phase.skipped > 0 && <span className="muted"> {t('{n} andere Dateien übersprungen.', { n: phase.skipped })}</span>}
          </p>
          {phase.failed.length > 0 && (
            <details className="import-failed">
              <summary>{t('{n} fehlgeschlagen', { n: phase.failed.length })}</summary>
              <ul>{phase.failed.map((f) => <li key={f}>{f}</li>)}</ul>
            </details>
          )}
          <button className="btn primary" onClick={() => onDone(phase.folder)}>{t('Ordner öffnen')}</button>
        </div>
      )}

      {phase.step === 'error' && (
        <div className="import-result">
          <p className="error-text">{phase.message}</p>
          <button className="btn" onClick={() => setPhase({ step: 'pick' })}>{t('Andere Datei wählen')}</button>
        </div>
      )}
    </>
  )
}
