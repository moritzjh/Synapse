import Hint from '../components/Hint'
import { useEffect, useState } from 'react'
import { titleOf, type NoteSummary } from '../api'
import { Icon } from '../components/Icons'
import { CopyButton } from '../history/shared'
import { locale, t } from '../i18n'
import { shareApi, shareUrl, type Share, type Shares } from './api'

const dateFmt = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'short', year: 'numeric' })

/** All pages that can be read without signing in, and the switch for all of them. */
export default function SharesSection({ notes }: { notes: NoteSummary[] }) {
  const [data, setData] = useState<Shares | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)
  useEffect(() => {
    shareApi.get().then(setData).catch((e) => setError((e as Error).message))
  }, [])
  const run = async (job: () => Promise<Shares | void>) => {
    setBusy(true)
    setError(null)
    try {
      setData((await job()) ?? (await shareApi.get()))
    } catch (e) {
      setError((e as Error).message)
    } finally {
      setBusy(false)
    }
  }
  if (data?.missing === 'desktop' || (!data && !error)) return null

  const state = (s: Share) => {
    const now = notes.find((n) => n.id === s.note_id)
    if (s.note_id === null) return t('aus, die Notiz ist gelöscht')
    return [
      s.expired ? t('abgelaufen') : s.expires_at ? t('bis {date}', { date: dateFmt.format(s.expires_at) }) : '',
      s.password ? t('mit Passwort') : '',
      now && now.updated_at !== s.version ? t('Notiz seitdem geändert') : '',
    ].filter(Boolean).join(' · ') || t('seit {date}', { date: dateFmt.format(s.created_at) })
  }
  return (
    <section className="set-section">
      <h2>{t('Geteilte Seiten')}</h2>
      <Hint short={t('Notizen, die andere über einen Link lesen können.')} full={t('Einzelne Notizen, die andere über einen Link lesen können, ohne sich anzumelden. Du teilst eine Notiz mit dem Knopf „Veröffentlichen“ über der Notiz.')} />
      {data?.missing === 'password' && <p className="muted small">{t('Dafür braucht dieses Synapse zuerst ein Passwort (oben unter Geräte).')}</p>}
      {data && !data.missing && (
        <>
          <label className="gp-row clickable dev-switch">
            <span>{t('Seiten über Links teilen')}</span>
            <input type="checkbox" className="switch" checked={data.enabled} disabled={busy} onChange={(e) => { const on = e.target.checked; run(() => shareApi.enable(on)) }} />
          </label>
          {!data.enabled && data.pages.length > 0 && <p className="muted small">{t('Zurzeit geht keiner dieser Links. Sie gehen wieder, wenn du das Teilen einschaltest.')}</p>}
          {data.enabled && data.pages.length === 0 && <p className="muted small">{t('Du teilst gerade keine Notiz.')}</p>}
          {data.pages.length > 0 && (
            <ul className="dev-list pub-list">
              {data.pages.map((s) => (
                <li key={s.id}>
                  <span className="dev-name">
                    <a href={s.path} target="_blank" rel="noreferrer">{titleOf(s.title)}</a>
                    <span className="muted small">{state(s)}</span>
                  </span>
                  <CopyButton small text={() => shareUrl(s)} label={t('Link kopieren')} />
                  <button
                    className="icon-btn"
                    disabled={busy}
                    title={t('Nicht mehr teilen')}
                    aria-label={t('„{title}“ nicht mehr teilen', { title: titleOf(s.title) })}
                    onClick={() => confirm(t('Den Link abschalten? Er funktioniert dann sofort nicht mehr, auch nicht nach erneutem Veröffentlichen.')) && run(() => shareApi.remove(s.id))}
                  >
                    <Icon name="x" />
                  </button>
                </li>
              ))}
            </ul>
          )}
        </>
      )}
      {error && <p className="error-text" role="alert">{error}</p>}
    </section>
  )
}
