import Hint from '../components/Hint'
import { useEffect, useState } from 'react'
import { locale, t } from '../i18n'

interface Backups {
  items: { id: string; at: number; bytes: number }[]
  /** The database was damaged or gone, and Synapse put back a copy by itself. */
  recovered: { at: number; from: number } | null
}

const dateFmt = new Intl.DateTimeFormat(locale, { weekday: 'short', day: 'numeric', month: 'long', hour: '2-digit', minute: '2-digit' })
const megabytes = (n: number) => t('{n} MB', { n: (n / 1048576).toLocaleString(locale, { maximumFractionDigits: 1 }) })

async function ask<T>(path = '', body?: object): Promise<T> {
  const res = await fetch('/api/backups' + path, body && { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) })
  const answer = await res.json()
  if (!res.ok) throw new Error(answer.error)
  return answer
}

/** Settings: the daily copies of the database, and going back to one of them. */
export default function BackupSection({ onRestart }: { onRestart: () => Promise<void> }) {
  const [data, setData] = useState<Backups | null>(null)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  useEffect(() => {
    ask<Backups>().then(setData).catch((e) => setError((e as Error).message))
  }, [])

  const run = async (work: () => Promise<unknown>) => {
    setBusy(true)
    setError(null)
    try {
      await work()
    } catch (e) {
      setError((e as Error).message)
    }
    setBusy(false)
  }
  const restore = (id: string, at: number) => {
    if (!confirm(t('Zum Stand von {when} zurückgehen? Lernfortschritt, Prüfungen und Chats sind dann wie damals. Deine Notizen bleiben, wie sie jetzt sind. Der jetzige Stand wird vorher gesichert.', { when: dateFmt.format(at) }))) return
    void run(async () => {
      await ask('/restore', { id })
      await onRestart()
    })
  }

  return (
    <section className="set-section">
      <h2>{t('Sicherungen')}</h2>
      <Hint short={t('Synapse sichert deinen Lernstand jeden Tag.')} full={[t('Deine Notizen sind Dateien in deinem Ordner. Lernfortschritt, Prüfungen und Chats liegen in einer Datenbank, die Synapse jeden Tag kopiert. Ist sie beschädigt, holt Synapse die letzte Kopie von selbst zurück.'), t('Die Kopien liegen auf diesem Computer. Gegen eine kaputte Festplatte hilft nur eine Kopie an einem anderen Ort.')]} />
      {data && data.items.length > 0 && (
        <ul className="backup-list">
          {data.items.map((b) => (
            <li key={b.id}>
              <span>{dateFmt.format(b.at)}</span>
              <span className="muted small">{megabytes(b.bytes)}</span>
              <button className="btn ghost small" disabled={busy} onClick={() => restore(b.id, b.at)}>{t('Zurückholen')}</button>
            </li>
          ))}
        </ul>
      )}
      {data && !data.items.length && <p className="muted small">{t('Noch keine Sicherung. Die erste entsteht kurz nach dem Start.')}</p>}
      <div className="set-row">
        <button className="btn" disabled={busy} onClick={() => void run(async () => setData(await ask<Backups>('', {})))}>{busy ? t('Einen Moment…') : t('Jetzt sichern')}</button>
      </div>
      {error && <p className="error-text">{error}</p>}
    </section>
  )
}

const SEEN = 'synapse.recovered'

/** Says once that a copy was put back, because what was learned since then is missing. */
export function RecoveredNotice() {
  const [found, setFound] = useState<Backups['recovered']>(null)
  useEffect(() => {
    // other devices may not ask for it
    ask<Backups>()
      .then(({ recovered }) => {
        let seen = null
        try {
          seen = localStorage.getItem(SEEN)
        } catch {
          /* private window */
        }
        if (recovered && seen !== String(recovered.at)) setFound(recovered)
      })
      .catch(() => {})
  }, [])
  if (!found) return null
  return (
    <div className="update-bar" role="status">
      <span>{t('Die Datenbank war beschädigt. Synapse hat die Sicherung von {when} zurückgeholt. Deine Notizen sind vollständig, Lernfortschritt seitdem fehlt.', { when: dateFmt.format(found.from) })}</span>
      <button
        className="update-close"
        title={t('Schließen')}
        onClick={() => {
          try {
            localStorage.setItem(SEEN, String(found.at))
          } catch {
            /* private window */
          }
          setFound(null)
        }}
      >
        ×
      </button>
    </div>
  )
}
