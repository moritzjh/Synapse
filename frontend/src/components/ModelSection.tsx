import Hint from './Hint'
import { useCallback, useEffect, useState } from 'react'
import { t } from '../i18n'

/** The model behind "similar notes": the shipped one or a larger, more accurate download. */

interface ModelInfo {
  id: string
  label: string
  builtin: boolean
  installed: boolean
  active: boolean
  /** No longer offered, only listed because it is here. */
  superseded?: boolean
  size: number
}
interface Download {
  id: string
  running: boolean
  done: number
  total: number
  error: string
}
interface Models {
  active: string
  models: ModelInfo[]
  download: Download | null
}

const ERRORS: Record<string, string> = {
  checksum: 'Die heruntergeladene Datei ist beschädigt (Prüfsumme stimmt nicht). Bitte noch einmal versuchen.',
  'not-writable': 'Synapse darf in seinen Einstellungsordner nicht schreiben.',
  cancelled: 'Abgebrochen.',
}
const errorText = (e: string) => (ERRORS[e] ? t(ERRORS[e]) : e.startsWith('download') ? t('Der Download ist fehlgeschlagen. Bist du online?') : e)

const mb = (bytes: number) => Math.round(bytes / 1e6)

async function call(path: string, method = 'GET'): Promise<Models> {
  const r = await fetch(`/api/semantic/models${path}`, { method })
  if (!r.ok) throw new Error((await r.json().catch(() => null))?.error ?? r.statusText)
  return r.json()
}

export default function ModelSection() {
  const [data, setData] = useState<Models | null>(null)
  const [busy, setBusy] = useState<string | null>(null)
  const [error, setError] = useState<string | null>(null)

  const load = useCallback(() => call('').then(setData).catch((e) => setError((e as Error).message)), [])
  useEffect(() => void load(), [load])

  const running = data?.download?.running
  useEffect(() => {
    if (!running) return
    const timer = setInterval(load, 700)
    return () => clearInterval(timer)
  }, [running, load])

  if (!data) return null
  const run = (id: string, path: string, method: string) => async () => {
    setBusy(id)
    setError(null)
    try {
      setData(await call(path, method))
    } catch (e) {
      setError((e as Error).message)
    } finally {
      setBusy(null)
    }
  }

  const describe = (m: ModelInfo) =>
    m.builtin
      ? t('Schnell, gut für die meisten Notizen')
      : m.superseded ? `${mb(m.size)} MB` : t('Trennt Themen besser, etwas langsamer · {n} MB', { n: mb(m.size) })

  return (
    <section className="set-section">
      <h2>{t('Notizen verknüpfen')}</h2>
      <Hint short={t('Findet Notizen, die zusammengehören. Nichts verlässt deinen Computer.')} full={[t('Ein lokales KI-Modell erkennt, welche Notizen zusammengehören („Ähnlich“ und die Verbindungen im Graphen). Es läuft auf deinem Computer, nichts wird gesendet.'), t('Nach einem Wechsel werden alle Notizen im Hintergrund neu verknüpft. Das genauere Modell kommt von Hugging Face und wird per Prüfsumme kontrolliert.')]} />
      <div className="model-list">
        {data.models.map((m) => {
          const dl = data.download?.id === m.id ? data.download : null
          return (
            <div key={m.id} className={`model-row ${m.active ? 'on' : ''}`}>
              <div className="model-text">
                <div className="model-name">
                  {m.builtin ? t('Standard') : m.superseded ? t('Früheres Modell') : t('Genauer')} <span className="muted small mono not-phone">{m.label}</span>
                  {m.active && <span className="opt-tag">{t('aktiv')}</span>}
                </div>
                <div className="muted small">{describe(m)}</div>
                {dl?.running && (
                  <div className="model-progress" role="progressbar" aria-valuenow={Math.round((dl.done / dl.total) * 100)} aria-valuemin={0} aria-valuemax={100}>
                    <span style={{ width: `${Math.min(100, (dl.done / dl.total) * 100)}%` }} />
                  </div>
                )}
                {dl?.running && <div className="muted small">{t('{a} von {b} MB', { a: mb(dl.done), b: mb(dl.total) })}</div>}
                {dl && !dl.running && dl.error && <div className="error-text small">{errorText(dl.error)}</div>}
              </div>
              <div className="model-actions">
                {dl?.running ? (
                  <button className="btn" onClick={run(m.id, '/cancel', 'POST')}>{t('Abbrechen')}</button>
                ) : !m.installed ? (
                  <button className="btn" disabled={!!running || busy !== null} onClick={run(m.id, `/${m.id}/download`, 'POST')}>
                    {t('Herunterladen')}
                  </button>
                ) : !m.active ? (
                  <>
                    <button className="btn primary" disabled={busy !== null} onClick={run(m.id, `/${m.id}/use`, 'POST')}>
                      {busy === m.id ? t('Wird geladen …') : t('Verwenden')}
                    </button>
                    {!m.builtin && (
                      <button className="btn ghost" disabled={busy !== null} onClick={run(m.id, `/${m.id}`, 'DELETE')}>{t('Löschen')}</button>
                    )}
                  </>
                ) : null}
              </div>
            </div>
          )
        })}
      </div>
      {error && <p className="error-text">{error}</p>}
    </section>
  )
}
