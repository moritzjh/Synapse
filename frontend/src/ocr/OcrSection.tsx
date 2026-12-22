import Hint from '../components/Hint'
import { useCallback, useEffect, useState } from 'react'
import { t } from '../i18n'
import { ocrApi, type OcrStatus } from './api'
import { pauseScans, readScans, resumeScans, useOcrProgress } from './runner'

const ERRORS: Record<string, string> = {
  checksum: 'Die heruntergeladene Datei ist beschädigt (Prüfsumme stimmt nicht). Bitte noch einmal versuchen.',
  'not-writable': 'Synapse darf in seinen Einstellungsordner nicht schreiben.',
  cancelled: 'Abgebrochen.',
}
const errorText = (e: string) => t(ERRORS[e] ?? 'Der Download ist fehlgeschlagen. Bist du online?')
const mb = (bytes: number) => Math.round(bytes / 1e6)

/** Settings: get, stop and remove the text recognition for scans. */
export default function OcrSection() {
  const [status, setStatus] = useState<OcrStatus | null>(null)
  const [left, setLeft] = useState<number | null>(null)
  const [error, setError] = useState<string | null>(null)
  const progress = useOcrProgress()
  const load = useCallback(() => ocrApi.status().then(setStatus, (e) => setError((e as Error).message)), [])
  useEffect(() => void load(), [load, progress.running]) // it can also be stopped in the sidebar

  const downloading = status?.download.running
  useEffect(() => {
    if (!downloading) return
    const timer = setInterval(load, 700)
    return () => clearInterval(timer)
  }, [downloading, load])
  const installed = status?.installed
  useEffect(() => {
    if (installed) void readScans()
  }, [installed])
  useEffect(() => {
    if (installed && !progress.running) ocrApi.pending().then((p) => setLeft(p.reduce((n, f) => n + f.pages.length, 0)), () => {})
  }, [installed, progress.running])

  if (!status) return error ? <p className="error-text">{error}</p> : null
  const run = (action: () => Promise<unknown>) => async () => {
    setError(null)
    try {
      await action()
      await load()
    } catch (e) {
      setError((e as Error).message)
    }
  }
  const { download } = status
  const state = progress.running
    ? t('Liest Seite {a} von {b}', { a: progress.done + 1, b: progress.total })
    : left === 0
      ? t('Alles gelesen. Neue Scans kommen von selbst dazu.')
      : left && (status.auto ? t('{n} Seiten warten.', { n: left }) : t('Angehalten, {n} Seiten warten.', { n: left }))
  return (
    <section className="set-section">
      <h2>{t('Text in Scans und Bildern')}</h2>
      <Hint short={t('Macht eingescannte PDFs und Bilder durchsuchbar.')} full={[t('Erkennt den Text in eingescannten PDFs und in Bildern deiner Notizen, damit du ihn suchen, markieren und danach fragen kannst. Das passiert auf deinem Rechner, nichts wird gesendet.'), t('Gelesen wird, solange Synapse offen ist, eine Seite nach der anderen. Der Download kommt vom Python-Paketverzeichnis (PyPI) und wird per Prüfsumme kontrolliert.')]} />
      <div className="model-list">
        <div className={`model-row ${installed ? 'on' : ''}`}>
          <div className="model-text">
            <div className="model-name">{t('Texterkennung')} {installed && <span className="opt-tag">{t('aktiv')}</span>}</div>
            <div className="muted small">{installed ? state : t('Gedruckter Text auf Deutsch, Englisch und in weiteren Sprachen, keine Handschrift · {n} MB Download', { n: mb(status.size) })}</div>
            {(download.running || progress.running) && (
              <Bar part={download.running ? download.done / download.total : progress.done / Math.max(1, progress.total)} />
            )}
            {download.running && <div className="muted small">{t('{a} von {b} MB', { a: mb(download.done), b: mb(download.total) })}</div>}
            {!download.running && !installed && download.error && <div className="error-text small">{errorText(download.error)}</div>}
          </div>
          <div className="model-actions">
            {download.running ? (
              <button className="btn" onClick={run(ocrApi.cancel)}>{t('Abbrechen')}</button>
            ) : !installed ? (
              <button className="btn" onClick={run(ocrApi.download)}>{t('Herunterladen')}</button>
            ) : (
              <>
                {status.auto ? (
                  !!(left || progress.running) && <button className="btn" onClick={run(pauseScans)}>{t('Anhalten')}</button>
                ) : (
                  <button className="btn" onClick={run(resumeScans)}>{t('Weiter')}</button>
                )}
                <button className="btn ghost" disabled={progress.running} onClick={run(ocrApi.remove)}>{t('Löschen')}</button>
              </>
            )}
          </div>
        </div>
      </div>
      {(error ?? progress.error) && <p className="error-text">{error ?? progress.error}</p>}
    </section>
  )
}

function Bar({ part }: { part: number }) {
  const percent = Math.min(100, Math.round(part * 100))
  return (
    <div className="model-progress" role="progressbar" aria-valuenow={percent} aria-valuemin={0} aria-valuemax={100}>
      <span style={{ width: `${percent}%` }} />
    </div>
  )
}
