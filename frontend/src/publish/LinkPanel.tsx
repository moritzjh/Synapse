import { useState } from 'react'
import { isoDay } from '../components/daily'
import { Icon } from '../components/Icons'
import { CopyButton } from '../history/shared'
import { locale, t } from '../i18n'
import { reach, shareApi, shareUrl, type Share, type ShareOptions, type Shares } from './api'
import type { Page } from './site'

const dateFmt = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'long', year: 'numeric' })
const REACH = {
  here: t('Du hast Synapse unter einer Adresse geöffnet, die nur auf diesem Computer gilt. Andere können den Link so nicht öffnen.'),
  network: t('Mit dieser Adresse geht der Link nur im selben Netzwerk (oder VPN) wie dein Server.'),
  internet: t('Jeder im Internet, der den Link hat, kann die Seite lesen.'),
}

/** End of the chosen day, where the user is. */
const endOf = (day: string) => (day ? new Date(`${day}T23:59:59.999`).getTime() : null)

interface Props {
  shares: Shares | 'elsewhere' | null
  share: Share | null
  page: Page | null
  html: string | null
  onShares: (s: Shares) => void
  onShare: (s: Share | null) => void
}

export default function LinkPanel({ shares, share, page, html, onShares, onShare }: Props) {
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const [editing, setEditing] = useState(false)
  const [password, setPassword] = useState('')
  const [protect, setProtect] = useState(false)
  const [day, setDay] = useState('')

  const run = async (job: () => Promise<void>) => {
    setBusy(true)
    setError(null)
    try {
      await job()
    } catch (e) {
      setError((e as Error).message)
    } finally {
      setBusy(false)
    }
  }

  if (!shares) return null
  if (shares === 'elsewhere') return <p className="pub-hint">{t('Links verwaltest du dort, wo du mit dem Passwort angemeldet bist, nicht auf einem verbundenen Gerät. Als Datei speichern geht auch hier.')}</p>
  if (shares.missing === 'desktop')
    return <p className="pub-hint">{t('Links gibt es nur, wenn Synapse auf einem eigenen Server läuft. Dieses Synapse läuft auf deinem Computer und ist absichtlich nicht für andere erreichbar. Speichere die Notiz als Datei oder Website, die kannst du überall weitergeben.')}</p>
  if (shares.missing === 'password')
    return <p className="pub-hint">{t('Dieses Synapse hat noch kein Passwort: Wer die Adresse kennt, könnte alle deine Notizen öffnen. Lege zuerst unter Einstellungen → Geräte ein Passwort fest, dann kannst du Links erstellen.')}</p>
  if (!shares.enabled)
    return (
      <div className="pub-hint">
        <p>{t('Links sind ausgeschaltet. Eingeschaltet kann jeder, der einen Link von dir hat, genau diese eine Seite ohne Anmeldung lesen, sonst nichts. Du siehst alle Links in den Einstellungen und kannst sie dort jederzeit abschalten.')}</p>
        <button className="btn" disabled={busy} onClick={() => run(async () => onShares(await shareApi.enable(true)))}>{t('Links einschalten')}</button>
        {error && <p className="error-text" role="alert">{error}</p>}
      </div>
    )

  const tooShort = protect && password.length < 6 && !(share?.password && editing && !password)
  const options = (): ShareOptions => ({
    ...(protect ? (password ? { password } : {}) : { password: null }),
    expires_at: endOf(day),
  })
  const publish = (extra: ShareOptions) =>
    run(async () => {
      onShare(await shareApi.publish({ note_id: page!.note.id, title: page!.note.title, html: html!, version: page!.note.updated_at, ...extra }))
      setPassword('')
      setEditing(false)
    })

  const form = (
    <>
      <label className="set-check">
        <input type="checkbox" checked={protect} onChange={(e) => setProtect(e.target.checked)} />
        {t('Mit Passwort schützen')}
      </label>
      {protect && (
        <input
          className="text-input"
          type="text"
          value={password}
          maxLength={200}
          autoComplete="off"
          spellCheck={false}
          placeholder={share?.password ? t('Unverändert lassen oder neues Passwort') : t('Passwort (mindestens 6 Zeichen)')}
          aria-label={t('Passwort für diese Seite')}
          onChange={(e) => setPassword(e.target.value)}
        />
      )}
      <label className="pub-date">
        <span>{t('Lesbar bis')}</span>
        <input className="text-input" type="date" min={isoDay()} value={day} onChange={(e) => setDay(e.target.value)} />
        <span className="muted small">{day ? '' : t('ohne Ende')}</span>
      </label>
    </>
  )

  return (
    <div className="pub-link">
      {share && !editing ? (
        <>
          <input className="text-input mono" readOnly aria-label={t('Adresse der Seite')} value={shareUrl(share)} onFocus={(e) => e.target.select()} />
          <div className="set-row">
            <CopyButton text={() => shareUrl(share)} label={t('Link kopieren')} />
            <a className="btn ghost" href={share.path} target="_blank" rel="noreferrer">{t('Ansehen')}</a>
          </div>
          <p className="muted small">
            {[
              t('Stand vom {date}', { date: dateFmt.format(share.updated_at) }),
              share.password ? t('mit Passwort') : '',
              share.expires_at ? (share.expired ? t('abgelaufen') : t('lesbar bis {date}', { date: dateFmt.format(share.expires_at) })) : '',
            ].filter(Boolean).join(' · ')}
          </p>
          {page && page.note.updated_at !== share.version && <p className="pub-hint">{t('Du hast die Notiz seitdem geändert. Andere sehen weiter den alten Stand, bis du neu veröffentlichst.')}</p>}
          <div className="set-row">
            <button className="btn primary" disabled={busy || !html} onClick={() => publish({})}>{t('Neu veröffentlichen')}</button>
            <button
              className="btn"
              onClick={() => {
                setProtect(share.password)
                setDay(share.expires_at && !share.expired ? isoDay(new Date(share.expires_at)) : '')
                setEditing(true)
              }}
            >
              {t('Passwort & Enddatum')}
            </button>
            <button
              className="btn ghost danger"
              disabled={busy}
              onClick={() => confirm(t('Den Link abschalten? Er funktioniert dann sofort nicht mehr, auch nicht nach erneutem Veröffentlichen.')) && run(async () => {
                await shareApi.remove(share.id)
                onShare(null)
              })}
            >
              {t('Nicht mehr teilen')}
            </button>
          </div>
        </>
      ) : (
        <>
          {form}
          <div className="set-row">
            {share ? (
              <>
                <button className="btn primary" disabled={busy || tooShort} onClick={() => run(async () => {
                  onShare(await shareApi.update(share.id, options()))
                  setPassword('')
                  setEditing(false)
                })}>{t('Speichern')}</button>
                <button className="btn ghost" onClick={() => setEditing(false)}>{t('Abbrechen')}</button>
              </>
            ) : (
              <button className="btn primary" disabled={busy || tooShort || !html} onClick={() => publish(options())}><Icon name="link" /> {t('Link erstellen')}</button>
            )}
          </div>
        </>
      )}
      <p className="muted small">{REACH[reach()]}</p>
      {error && <p className="error-text" role="alert">{error}</p>}
    </div>
  )
}
