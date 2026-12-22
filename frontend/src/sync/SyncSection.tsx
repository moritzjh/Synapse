import Hint from '../components/Hint'
import { useCallback, useEffect, useRef, useState } from 'react'
import { accessRequest } from '../auth'
import { titleOf } from '../api'
import { canvasTitle } from '../canvas/names'
import { Icon } from '../components/Icons'
import { locale, t } from '../i18n'
import { syncApi, type Conflict, type Pairing, type Peer, type SyncStatus } from './api'

interface Lan {
  lan: { available: boolean; on: boolean; port: number; addresses: { ip: string; kind: 'lan' | 'tailscale' }[] }
}

const relFmt = new Intl.RelativeTimeFormat(locale, { numeric: 'auto' })
function ago(ms: number) {
  const minutes = Math.round((Date.now() - ms) / 60_000)
  if (minutes < 1) return t('gerade eben')
  if (minutes < 60) return relFmt.format(-minutes, 'minute')
  const hours = Math.round(minutes / 60)
  return hours < 24 ? relFmt.format(-hours, 'hour') : relFmt.format(-Math.round(hours / 24), 'day')
}

const CONNECT_ERRORS: Record<string, string> = {
  address: t('Das ist keine gültige Adresse. Gib sie so ein, wie sie auf dem anderen Gerät steht.'),
  unreachable: t('Unter dieser Adresse antwortet niemand. Läuft Synapse dort, und sind beide Geräte im selben Netzwerk?'),
  not_listening: t('Das andere Gerät wartet gerade nicht. Klicke dort auf „Auf Verbindung warten“ und versuche es noch einmal.'),
  not_synapse: t('Unter dieser Adresse antwortet kein passendes Synapse. Prüfe die Adresse, und ob beide Geräte dieselbe Version haben.'),
  busy: t('Das andere Gerät verbindet sich gerade mit einem anderen. Warte kurz.'),
  self: t('Das ist die Adresse dieses Computers. Gib die des anderen ein.'),
  version: t('Die beiden Geräte haben verschiedene Versionen von Synapse. Aktualisiere beide.'),
}
const PAIR_ERRORS: Record<string, string> = {
  different: t('Die Zahlen waren verschieden, deshalb wurde nichts verbunden. Versuche es noch einmal. Passiert es wieder, nutze ein anderes Netzwerk.'),
  declined: t('Auf dem anderen Gerät wurde abgebrochen. Es wurde nichts verbunden.'),
  timeout: t('Es hat zu lange gedauert. Beginne noch einmal.'),
  unreachable: t('Das andere Gerät ist nicht mehr erreichbar.'),
  broken: t('Die Verbindung wurde gestört. Beginne noch einmal.'),
}
const SYNC_ERRORS: Record<string, string> = {
  proxy: t('Der Webserver vor dem anderen Synapse nimmt keine großen Anfragen an. Erlaube dort mindestens 30 MB (nginx: client_max_body_size).'),
  removed: t('Das andere Gerät kennt dieses nicht mehr. Entferne es hier und verbinde beide neu.'),
  not_synapse: t('Unter der Adresse antwortet nicht das verbundene Gerät. Hat sie sich geändert?'),
  version: t('Die beiden Geräte haben verschiedene Versionen von Synapse. Aktualisiere beide.'),
}
const PROBLEMS: Record<string, string> = {
  too_large: t('zu groß'),
  invalid: t('konnte nicht gelesen werden'),
  refused: t('vom anderen Gerät nicht angenommen'),
}

/** Keeps this copy and another one (a computer or the person's own server) up to date. */
export default function SyncSection({ onOpenNote, onOpenCanvas }: { onOpenNote: (id: number) => void; onOpenCanvas: (path: string) => void }) {
  const [data, setData] = useState<SyncStatus | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [adding, setAdding] = useState(false)
  const [conflicts, setConflicts] = useState<Conflict[]>([])

  const refresh = useCallback(async () => {
    const next = await syncApi.status().catch(() => null)
    if (!next) return
    setData(next)
    setConflicts(next.conflicts ? await syncApi.conflicts().catch(() => []) : [])
  }, [])
  const active = !!data && (data.peers.some((p) => p.state === 'syncing') || (!!data.pairing && !['done', 'failed'].includes(data.pairing.state)))
  useEffect(() => {
    void refresh()
    const timer = setInterval(() => !document.hidden && void refresh(), active ? 1000 : 3000)
    return () => clearInterval(timer)
  }, [refresh, active])

  const run = async (action: () => Promise<unknown>) => {
    setError(null)
    try {
      await action()
    } catch (e) {
      setError(CONNECT_ERRORS[(e as Error).message] ?? (e as Error).message)
    }
    await refresh()
  }
  if (!data) return null

  // reopened while a connection is being made
  const showing = adding || (!!data.pairing && !['done', 'failed'].includes(data.pairing.state))
  return (
    <section className="set-section" aria-labelledby="sync-title">
      <h2 id="sync-title">{t('Synchronisieren')}</h2>
      <Hint short={t('Hält zwei Computer auf demselben Stand.')} full={t('Halte zwei Computer oder deinen eigenen Synapse-Server auf demselben Stand. Jedes Gerät hat alle Notizen und funktioniert auch allein. Was du änderst, wird ausgetauscht, sobald sich beide erreichen.')} />
      {data.peers.length > 0 && (
        <ul className="sync-list">
          {data.peers.map((p) => <PeerCard key={p.id} peer={p} run={run} onOpenNote={onOpenNote} />)}
        </ul>
      )}
      {conflicts.length > 0 && (
        <div className="sync-conflicts">
          <b>{conflicts.length === 1 ? t('Auf zwei Geräten zugleich geändert') : t('{n}-mal auf zwei Geräten zugleich geändert', { n: conflicts.length })}</b>
          <p className="muted small">{t('Es ist nichts verloren: Beide Fassungen sind da. Öffne sie und wähle, was bleiben soll.')}</p>
          <ul>
            {conflicts.map((c) => (
              <li key={c.canvas ?? c.id}>
                <button className="sync-link" onClick={() => (c.canvas ? onOpenCanvas(c.canvas) : onOpenNote(c.id))}>
                  <Icon name={c.canvas ? 'canvas' : 'note'} /> {c.canvas ? canvasTitle(c.canvas) : titleOf(c.title)}</button>
                {c.second && (
                  <>
                    <span className="muted small">{t('zweite Fassung')}</span>
                    <button className="btn small ghost" title={t('Beide behalten und hier nicht mehr anzeigen')} onClick={() => run(() => syncApi.resolved(c))}>{t('Behalten')}</button>
                  </>
                )}
              </li>
            ))}
          </ul>
        </div>
      )}
      {showing ? (
        <ConnectCard data={data} onData={setData} onClose={() => { setAdding(false); void run(() => syncApi.listen(false)) }} />
      ) : (
        <div className="set-row">
          <button className={`btn ${data.peers.length ? '' : 'primary'}`} onClick={() => setAdding(true)}><Icon name="plus" /> {t('Computer oder Server verbinden')}</button>
        </div>
      )}
      {error && <p className="error-text" role="alert">{error}</p>}
    </section>
  )
}

function PeerCard({ peer: p, run, onOpenNote }: { peer: Peer; run: (a: () => Promise<unknown>) => Promise<void>; onOpenNote: (id: number) => void }) {
  const [address, setAddress] = useState<string | null>(null)
  const remove = () => confirm(t('„{name}“ nicht mehr synchronisieren? Die Notizen bleiben auf beiden Geräten.', { name: p.name })) && run(() => syncApi.remove(p.id))
  const status = () => {
    if (p.state === 'syncing') return p.total > 20 ? t('Synchronisiert… {done} von {total}', { done: p.done, total: p.total }) : t('Synchronisiert…')
    if (p.state === 'error') return SYNC_ERRORS[p.error] ?? t('Das hat nicht geklappt. Synapse versucht es wieder.')
    const last = p.last_at ? t('Zuletzt synchronisiert: {when}', { when: ago(p.last_at) }) : t('Noch nicht synchronisiert')
    if (p.state === 'offline') return `${t('Gerade nicht erreichbar.')} ${last}`
    if (!p.url) return `${last}. ${t('Das andere Gerät meldet sich von selbst.')}`
    return last
  }
  const asking = p.state === 'ask' || p.state === 'ask_delete'
  return (
    <li className="sync-peer">
      <div className="sync-head">
        <span className={`sync-dot ${p.state}`} aria-hidden="true" />
        <span className="dev-name">{p.name}</span>
        <button className="icon-btn" title={t('Entfernen')} aria-label={t('{name} entfernen', { name: p.name })} onClick={remove}><Icon name="x" /></button>
      </div>
      {!asking && <p className={`small ${p.state === 'error' ? 'error-text' : 'muted'}`} role="status">{status()}</p>}
      {!asking && p.state === 'error' && !SYNC_ERRORS[p.error] && <p className="muted small sync-detail">{p.error}</p>}
      {!asking && p.state !== 'syncing' && p.waiting > 0 && (
        <p className="muted small">{p.waiting === 1 ? t('1 geänderte Notiz wartet auf den Austausch.') : t('{n} geänderte Notizen warten auf den Austausch.', { n: p.waiting >= 1000 ? '1000+' : p.waiting })}</p>
      )}

      {p.state === 'ask' && p.ask && (
        <div className="sync-ask">
          <div className="sync-count">
            <span><b>{p.ask.here}</b> {t('Notizen hier')}</span>
            <span><b>{p.ask.there}</b> {t('Notizen auf {name}', { name: p.name })}</span>
          </div>
          <p className="muted small">
            {p.ask.other_vault ? t('Auf dem anderen Gerät ist jetzt ein anderer Notizordner geöffnet.') + ' ' : ''}
            {t('Danach haben beide Geräte alle Notizen und Leinwände. Es wird nichts gelöscht, und gleiche Notizen gibt es nur einmal. Vorher legt Synapse auf beiden Geräten eine Sicherungskopie an.')}
          </p>
          <div className="set-row">
            <button className="btn primary" onClick={() => run(() => syncApi.begin(p.id))}>{t('Zusammenführen')}</button>
            <button className="btn ghost" onClick={remove}>{t('Doch nicht')}</button>
          </div>
        </div>
      )}
      {p.state === 'ask_delete' && p.ask && (
        <div className="sync-ask">
          <b>{p.ask.where === 'here' ? t('{n} von {of} Notizen und Leinwänden hier löschen?', { n: p.ask.count ?? 0, of: p.ask.of ?? 0 }) : t('{n} von {of} Notizen und Leinwänden auf {name} löschen?', { n: p.ask.count ?? 0, of: p.ask.of ?? 0, name: p.name })}</b>
          <p className="muted small">
            {p.ask.where === 'here' ? t('Sie wurden auf {name} gelöscht. Weil es so viele sind, fragt Synapse lieber nach.', { name: p.name }) : t('Sie wurden hier gelöscht. Weil es so viele sind, fragt Synapse lieber nach.')}
          </p>
          <div className="set-row">
            <button className="btn" onClick={() => run(() => syncApi.deletions(p.id, false))}>{t('Behalten')}</button>
            <button className="btn ghost danger" onClick={() => run(() => syncApi.deletions(p.id, true))}>{t('In den Papierkorb')}</button>
          </div>
        </div>
      )}

      {p.problems.length > 0 && (
        <details className="sync-problems">
          <summary>{p.problems.length === 1 ? t('Eine Sache konnte nicht übertragen werden') : t('{n} Sachen konnten nicht übertragen werden', { n: p.problems.length })}</summary>
          <ul>
            {p.problems.slice(0, 50).map((x, i) => (
              <li key={i}>
                {x.note ? <button className="sync-link" onClick={() => onOpenNote(x.note!)}>{titleOf(x.title)}</button> : x.title || t('Unbekannt')} <span className="muted">({PROBLEMS[x.why] ?? x.why})</span>
              </li>
            ))}
          </ul>
        </details>
      )}
      {p.url && !asking && (
        address !== null ? (
          <form className="set-row" onSubmit={(e) => { e.preventDefault(); void run(() => syncApi.change(p.id, { url: address })).then(() => setAddress(null)) }}>
            <input className="text-input grow" autoFocus aria-label={t('Adresse des anderen Geräts')} value={address} onChange={(e) => setAddress(e.target.value)} />
            <button className="btn primary" disabled={!address.trim()}>{t('Speichern')}</button>
            <button type="button" className="btn ghost" onClick={() => setAddress(null)}>{t('Abbrechen')}</button>
          </form>
        ) : (
          <div className="set-row">
            <button className="btn small" disabled={p.state === 'syncing'} onClick={() => run(() => syncApi.now(p.id))}>{t('Jetzt synchronisieren')}</button>
            {(p.state === 'offline' || p.state === 'error') && <button className="btn small ghost" onClick={() => setAddress(p.url)}>{t('Adresse ändern')}</button>}
            <label className="sync-auto">
              <input type="checkbox" className="switch" checked={p.auto} onChange={(e) => run(() => syncApi.change(p.id, { auto: e.target.checked }))} />
              {t('automatisch')}
            </label>
          </div>
        )
      )}
    </li>
  )
}

/** The card, not "Yes": pressing Enter once too often must not confirm a number nobody has looked at. */
const focusCard = (el: HTMLElement | null) => el?.focus()

/** Connecting two devices: one waits, the other enters its address, both compare a number. */
function ConnectCard({ data, onData, onClose }: { data: SyncStatus; onData: (d: SyncStatus) => void; onClose: () => void }) {
  const [lan, setLan] = useState<Lan['lan'] | null>(null)
  const [address, setAddress] = useState('')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  // a pairing that was over before this card opened is of no interest
  const old = useRef(data.pairing && ['done', 'failed'].includes(data.pairing.state) ? data.pairing.number + data.pairing.state : null)
  const pairing: Pairing | null = data.pairing && data.pairing.number + data.pairing.state !== old.current ? data.pairing : null

  useEffect(() => {
    accessRequest<Lan>('/access').then((a) => setLan(a.lan)).catch(() => {})
  }, [])
  const run = async (action: () => Promise<SyncStatus>) => {
    setBusy(true)
    setError(null)
    try {
      onData(await action())
    } catch (e) {
      setError(CONNECT_ERRORS[(e as Error).message] ?? (e as Error).message)
    } finally {
      setBusy(false)
    }
  }
  const listen = () =>
    run(async () => {
      if (lan?.available && !lan.on) setLan((await accessRequest<Lan>('/access', 'PUT', { lan: true })).lan)
      return syncApi.listen(true)
    })

  if (pairing?.state === 'compare' || pairing?.state === 'waiting')
    return (
      <div className="dev-card sync-card" role="group" aria-label={t('Zahlen vergleichen')} tabIndex={-1} ref={focusCard}>
        <b>{t('Steht auf „{name}“ dieselbe Zahl?', { name: pairing.name })}</b>
        <span className="sync-number" aria-live="polite">{pairing.number}</span>
        {pairing.state === 'waiting' ? (
          <span className="muted small" role="status">{t('Bestätige die Zahl jetzt auch auf dem anderen Gerät.')}</span>
        ) : (
          <span className="muted small">{t('Schau auf beide Bildschirme. Nur wenn die Zahl gleich ist, sprechen die Geräte wirklich miteinander und niemand hört mit.')}</span>
        )}
        <div className="set-row">
          {pairing.state === 'compare' && <button className="btn primary" disabled={busy} onClick={() => run(() => syncApi.confirm(true))}>{t('Ja, dieselbe')}</button>}
          {pairing.state === 'compare' && <button className="btn" disabled={busy} onClick={() => run(() => syncApi.confirm(false))}>{t('Nein')}</button>}
          {pairing.state === 'waiting' && <button className="btn ghost" onClick={onClose}>{t('Abbrechen')}</button>}
        </div>
        {error && <span className="error-text small" role="alert">{error}</span>}
      </div>
    )
  if (pairing?.state === 'done')
    return (
      <div className="dev-card dev-done" role="status">
        <b>✓ {t('{name} ist verbunden', { name: pairing.name })}</b>
        <span className="muted small">{pairing.started_here ? t('Oben siehst du gleich, wie viele Notizen auf beiden Geräten sind. Dann kannst du sie zusammenführen.') : t('Auf dem anderen Gerät steht jetzt, wie viele Notizen beide haben. Führe sie dort zusammen.')}</span>
        <button className="btn" onClick={onClose}>{t('Fertig')}</button>
      </div>
    )
  if (pairing?.state === 'failed')
    return (
      <div className="dev-card dev-done" role="alert">
        <span className="error-text">{PAIR_ERRORS[pairing.error] ?? pairing.error}</span>
        <button className="btn" onClick={onClose}>{t('Schließen')}</button>
      </div>
    )
  if (pairing?.state === 'listening') {
    const addresses = lan?.available ? lan.addresses.map((a) => ({ text: `${a.ip}:${lan.port}`, kind: a.kind })) : [{ text: location.origin, kind: 'lan' as const }]
    return (
      <div className="dev-card sync-card">
        <b>{t('Dieses Gerät wartet auf das andere')}</b>
        <span className="small">{t('Öffne auf dem anderen Gerät Einstellungen → Geräte → „Computer oder Server verbinden“ und gib dort ein:')}</span>
        {addresses.map((a) => (
          <span key={a.text} className="sync-address">
            <code className="set-code">{a.text}</code>
            {a.kind === 'tailscale' && <span className="muted small">{t('Tailscale (auch unterwegs)')}</span>}
          </span>
        ))}
        {!addresses.length && <span className="error-text small">{t('Dieser Computer ist mit keinem Netzwerk verbunden.')}</span>}
        <span className="muted small dev-left">{t('Wartet noch {time}', { time: `${Math.floor(pairing.seconds / 60)}:${String(pairing.seconds % 60).padStart(2, '0')}` })}</span>
        <div className="set-row"><button className="btn" onClick={onClose}>{t('Abbrechen')}</button></div>
      </div>
    )
  }
  return (
    <div className="dev-card sync-card">
      <Hint short={t('Ein Gerät wartet, das andere verbindet sich.')} full={t('Auf beiden Geräten muss Synapse laufen. Eins wartet, auf dem anderen gibst du dessen Adresse ein. Bei einem eigenen Server wartet der Server.')} />
      <div className="sync-choice">
        <div>
          <b>{t('1. Auf dem einen Gerät')}</b>
          <button className="btn" disabled={busy} onClick={listen}>{t('Auf Verbindung warten')}</button>
          {lan?.available && !lan.on && <span className="muted small">{t('Erlaubt dabei den Zugriff aus deinem Netzwerk.')}</span>}
        </div>
        <form onSubmit={(e) => { e.preventDefault(); void run(() => syncApi.connect(address)) }}>
          <b>{t('2. Auf dem anderen')}</b>
          <input className="text-input" value={address} autoCapitalize="none" autoCorrect="off" spellCheck={false} aria-label={t('Adresse des anderen Geräts')} placeholder={t('z. B. 192.168.1.20:47111')} onChange={(e) => setAddress(e.target.value)} />
          <button className="btn primary" disabled={busy || !address.trim()}>{busy ? t('Einen Moment…') : t('Verbinden')}</button>
        </form>
      </div>
      <NameField name={data.name} save={(n) => run(() => syncApi.rename(n))} />
      {error && <span className="error-text small" role="alert">{error}</span>}
      <div className="set-row"><button className="btn ghost" onClick={onClose}>{t('Abbrechen')}</button></div>
    </div>
  )
}

function NameField({ name, save }: { name: string; save: (name: string) => void }) {
  const [value, setValue] = useState(name)
  const done = () => value.trim() && value.trim() !== name && save(value.trim())
  return (
    <label className="sync-name small muted">
      {t('Dieses Gerät heißt')}
      <input className="text-input" value={value} maxLength={60} onChange={(e) => setValue(e.target.value)} onBlur={done} onKeyDown={(e) => e.key === 'Enter' && done()} />
    </label>
  )
}
