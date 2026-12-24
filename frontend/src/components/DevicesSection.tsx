import Hint from './Hint'
import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import { renderSVG } from 'uqr'
import { accessRequest, deviceName, formatCode, logout } from '../auth'
import { locale, t } from '../i18n'
import { Icon } from './Icons'

interface Device {
  id: string
  name: string
  /** browser: signed in here, device: paired in the same network, key: a program */
  kind: 'browser' | 'device' | 'key'
  created: number
  last_seen: number
  current: boolean
}

interface AccessData {
  lan: { available: boolean; on: boolean; port: number; addresses: { ip: string; kind: 'lan' | 'tailscale' }[] }
  password: { available: boolean; set: boolean; fixed: boolean }
  login_required: boolean
  devices: Device[]
}

const dateFmt = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'short', year: 'numeric' })
const relFmt = new Intl.RelativeTimeFormat(locale, { numeric: 'auto' })

/** The server notes the time once an hour, so nothing finer than hours. */
function lastUsed(ms: number) {
  const hours = Math.round((Date.now() - ms) / 3_600_000)
  if (hours < 2) return t('gerade benutzt')
  if (hours < 24) return t('zuletzt {when}', { when: relFmt.format(-hours, 'hour') })
  const days = Math.round(hours / 24)
  return t('zuletzt {when}', { when: days < 30 ? relFmt.format(-days, 'day') : dateFmt.format(ms) })
}

/** Which devices may use this Synapse, and connecting new ones. */
export default function DevicesSection() {
  const [data, setData] = useState<AccessData | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [connecting, setConnecting] = useState(false)
  const [busy, setBusy] = useState(false)

  const run = async (action: () => Promise<AccessData | void>) => {
    setBusy(true)
    setError(null)
    try {
      setData((await action()) ?? (await accessRequest<AccessData>('/access')))
      return true
    } catch (e) {
      setError((e as Error).message)
      return false
    } finally {
      setBusy(false)
    }
  }
  useEffect(() => {
    accessRequest<AccessData>('/access').then(setData).catch((e) => setError((e as Error).message))
  }, [])

  if (!data) return error ? <section className="set-section"><h2>{t('Geräte')}</h2><p className="error-text">{error}</p></section> : null

  const { lan, password } = data
  const reachable = lan.on || data.login_required
  return (
    <section className="set-section">
      <h2 className="same">{t('Geräte')}</h2>
      <p className="muted">
        {lan.available
          ? t('Öffne deine Notizen auf dem Handy. Dieser Computer muss dafür an sein.')
          : t('Diese Geräte dürfen auf deine Notizen zugreifen.')}
      </p>
      {lan.available && (
        <>
          <label className="gp-row clickable dev-switch">
            <span>{t('Zugriff von anderen Geräten im selben Netzwerk erlauben')}</span>
            <input
              type="checkbox"
              className="switch"
              checked={lan.on}
              disabled={busy}
              onChange={(e) => {
                const on = e.target.checked
                setConnecting(false)
                run(() => accessRequest<AccessData>('/access', 'PUT', { lan: on }))
              }}
            />
          </label>
          <Hint short={t('Nur im selben WLAN, und nur in einem, dem du vertraust.')} full={t('Beide Geräte müssen im selben WLAN sein. Fragt Windows nach der Firewall, erlaube den Zugriff für private Netzwerke. Die Verbindung im WLAN ist nicht verschlüsselt, nutze sie also nur in Netzwerken, denen du vertraust.')} />
        </>
      )}
      {password.available && <PasswordBox set={password.set} fixed={password.fixed} busy={busy} save={(p, current) => run(() => accessRequest<AccessData>('/access', 'PUT', { password: p, current, name: deviceName() }))} />}

      {reachable && !connecting && (
        <div className="set-row">
          <button className="btn primary" onClick={() => setConnecting(true)}><Icon name="plus" /> {t('Gerät verbinden')}</button>
          {data.login_required && <button className="btn ghost" onClick={() => logout().catch((e) => setError((e as Error).message))}>{t('Abmelden')}</button>}
        </div>
      )}
      {reachable && connecting && <ConnectCard data={data} onData={setData} onClose={() => setConnecting(false)} />}

      {data.devices.length > 0 && (
        <ul className="dev-list">
          {data.devices.map((d) => (
            <li key={d.id}>
              <span className="dev-name">
                {d.name}
                {d.current && <span className="opt-tag">{t('dieses Gerät')}</span>}
                {d.kind === 'key' && <span className="opt-tag">{t('KI-Zugang')}</span>}
              </span>
              <span className="muted small">{lastUsed(d.last_seen)}</span>
              <button
                className="icon-btn"
                disabled={busy}
                title={t('Zugriff entfernen')}
                aria-label={t('Zugriff von {name} entfernen', { name: d.name })}
                onClick={() => {
                  if (!confirm(d.current ? t('Dieses Gerät abmelden?') : t('„{name}“ den Zugriff entziehen?', { name: d.name }))) return
                  run(() => accessRequest(`/access/devices/${d.id}`, 'DELETE'))
                }}
              >
                <Icon name="x" />
              </button>
            </li>
          ))}
        </ul>
      )}
      {data.login_required && <KeyBox onCreated={() => run(async () => {})} />}
      {error && <p className="error-text">{error}</p>}
    </section>
  )
}

/** QR code and code for one new device; notices by itself when it has connected. */
function ConnectCard({ data, onData, onClose }: { data: AccessData; onData: (d: AccessData) => void; onClose: () => void }) {
  const [offer, setOffer] = useState<{ code: string; until: number } | null>(null)
  const [left, setLeft] = useState(0)
  const [error, setError] = useState<string | null>(null)
  const [joined, setJoined] = useState<string | null>(null)
  const [ip, setIp] = useState(data.lan.addresses[0]?.ip ?? '')
  const known = useRef(new Set(data.devices.map((d) => d.id)))

  const renew = useCallback(async () => {
    try {
      const r = await accessRequest<{ code: string; expires_in: number }>('/access/pair', 'POST', {})
      setOffer({ code: r.code, until: Date.now() + r.expires_in * 1000 })
      setLeft(r.expires_in)
      setError(null)
    } catch (e) {
      setError((e as Error).message)
    }
  }, [])
  useEffect(() => void renew(), [renew])

  useEffect(() => {
    if (!offer || joined) return
    const timer = setInterval(() => setLeft(Math.max(0, Math.ceil((offer.until - Date.now()) / 1000))), 500)
    return () => clearInterval(timer)
  }, [offer, joined])

  useEffect(() => {
    if (joined) return
    const timer = setInterval(async () => {
      const next = await accessRequest<AccessData>('/access').catch(() => null)
      const added = next?.devices.find((d) => d.kind !== 'key' && !known.current.has(d.id))
      if (!next || !added) return
      setJoined(added.name)
      onData(next)
    }, 2000)
    return () => clearInterval(timer)
  }, [joined, onData])

  const base = data.lan.on ? (ip ? `http://${ip}:${data.lan.port}` : '') : location.origin
  const svg = useMemo(() => (offer && base ? renderSVG(`${base}/#pair=${offer.code}`, { border: 3, whiteColor: '#fff', blackColor: '#000' }) : ''), [offer, base])

  if (joined)
    return (
      <div className="dev-card dev-done" role="status">
        <b>✓ {t('{name} ist verbunden', { name: joined })}</b>
        <span className="muted small">{t('Tipp: Wähle dort im Browser-Menü „Zum Startbildschirm“.')}</span>
        <button className="btn" onClick={onClose}>{t('Fertig')}</button>
      </div>
    )
  if (error || !base)
    return (
      <div className="dev-card dev-done">
        <span className="error-text">{error ?? t('Dieser Computer ist mit keinem Netzwerk verbunden.')}</span>
        <button className="btn" onClick={onClose}>{t('Schließen')}</button>
      </div>
    )
  if (!offer) return null

  const expired = left <= 0
  return (
    <div className="dev-card">
      <div className={`dev-qr ${expired ? 'expired' : ''}`} role="img" aria-label={t('QR-Code zum Verbinden')} dangerouslySetInnerHTML={{ __html: svg }} />
      <div className="dev-steps">
        <b>{t('Scanne den Code mit der Kamera deines Handys')}</b>
        <span className="muted small">{t('Oder öffne diese Adresse und gib den Code ein:')}</span>
        {data.lan.on && data.lan.addresses.length > 1 && (
          <select className="text-input" aria-label={t('Netzwerk')} value={ip} onChange={(e) => setIp(e.target.value)}>
            {data.lan.addresses.map((a) => (
              <option key={a.ip} value={a.ip}>{a.kind === 'tailscale' ? t('Tailscale (auch unterwegs)') : t('WLAN / Netzwerk')} · {a.ip}</option>
            ))}
          </select>
        )}
        <code className="set-code">{base}</code>
        <span className="dev-code">{formatCode(offer.code)}</span>
        <span className="muted small dev-left">
          {expired ? t('Der Code ist abgelaufen.') : t('Gültig noch {time}, für ein Gerät', { time: `${Math.floor(left / 60)}:${String(left % 60).padStart(2, '0')}` })}
        </span>
        <div className="set-row">
          {expired && <button className="btn primary" onClick={renew}>{t('Neuer Code')}</button>}
          <button className="btn" onClick={onClose}>{t('Schließen')}</button>
        </div>
      </div>
    </div>
  )
}

function PasswordBox({ set, fixed, busy, save }: { set: boolean; fixed: boolean; busy: boolean; save: (p: string | null, current: string) => Promise<boolean> }) {
  const [open, setOpen] = useState<'change' | 'remove' | null>(null)
  const [current, setCurrent] = useState('')
  const [value, setValue] = useState('')
  const close = () => {
    setOpen(null)
    setValue('')
    setCurrent('')
  }
  if (fixed) return <p className="muted small">{t('Das Passwort ist über SYNAPSE_PASSWORD festgelegt. Zum Ändern dort anpassen und Synapse neu starten.')}</p>
  return (
    <div className="dev-password">
      <p className="muted small">
        {set
          ? t('Synapse ist mit einem Passwort geschützt.')
          : t('Ohne Passwort darf Synapse nicht ins Internet.')}
      </p>
      {open ? (
        <form
          className="set-row"
          onSubmit={(e) => {
            e.preventDefault()
            save(open === 'remove' ? null : value, current).then((ok) => ok && close())
          }}
        >
          {open === 'remove' && <span className="small dev-wide">{t('Ohne Passwort kann jeder, der diese Adresse öffnen kann, deine Notizen lesen und ändern.')}</span>}
          {set && <input className="text-input grow" type="password" autoFocus autoComplete="current-password" value={current} placeholder={t('Jetziges Passwort')} aria-label={t('Jetziges Passwort')} onChange={(e) => setCurrent(e.target.value)} />}
          {open === 'change' && <input className="text-input grow" type="password" autoFocus={!set} autoComplete="new-password" minLength={8} value={value} placeholder={t('Neues Passwort (mindestens 8 Zeichen)')} aria-label={t('Neues Passwort')} onChange={(e) => setValue(e.target.value)} />}
          <button className={`btn ${open === 'remove' ? 'danger' : 'primary'}`} disabled={busy || (set && !current) || (open === 'change' && value.length < 8)}>{open === 'remove' ? t('Passwort entfernen') : t('Speichern')}</button>
          <button type="button" className="btn ghost" onClick={close}>{t('Abbrechen')}</button>
          {set && open === 'change' && <span className="muted small dev-wide">{t('Alle anderen Geräte müssen sich danach neu anmelden. Schlüssel für KI-Programme bleiben gültig.')}</span>}
        </form>
      ) : (
        <div className="set-row">
          <button className="btn" onClick={() => setOpen('change')}>{set ? t('Passwort ändern') : t('Passwort festlegen')}</button>
          {set && (
            <button className="btn ghost danger" onClick={() => setOpen('remove')}>{t('Passwort entfernen')}</button>
          )}
        </div>
      )}
    </div>
  )
}

/** With a login, AI programs need a key of their own to use MCP. */
function KeyBox({ onCreated }: { onCreated: () => void }) {
  const [token, setToken] = useState<string | null>(null)
  const [copied, setCopied] = useState(false)
  const [error, setError] = useState<string | null>(null)
  return (
    <div className="dev-key">
      <p className="muted small">{t('Schlüssel, mit dem KI-Programme deine Notizen lesen.')}</p>
      {token ? (
        <>
          <div className="set-row">
            <code className="set-code grow dev-token">{token}</code>
            {/* only offered on https and localhost */}
            {navigator.clipboard && <button className="btn" onClick={() => navigator.clipboard.writeText(token).then(() => setCopied(true))}>{copied ? t('Kopiert') : t('Kopieren')}</button>}
          </div>
          <p className="muted small">{t('Kopiere ihn jetzt, er wird nur einmal angezeigt (Bearer-Token).')}</p>
        </>
      ) : (
        <div className="set-row">
          <button
            className="btn"
            onClick={async () => {
              setError(null)
              try {
                setToken((await accessRequest<{ token: string }>('/access/keys', 'POST', { name: t('KI-Programm') })).token)
                onCreated()
              } catch (e) {
                setError((e as Error).message)
              }
            }}
          >
            {t('Schlüssel erstellen')}
          </button>
        </div>
      )}
      {error && <p className="error-text">{error}</p>}
    </div>
  )
}
