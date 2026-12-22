import Hint from '../components/Hint'
import { useEffect, useState } from 'react'
import { t } from '../i18n'
import { ago, switchOff, switchOn } from '.'
import { contents } from './pack'
import { available, canStartOffline, enabled, useOffline } from './state'

/** Settings: whether this device keeps copies, what they are, and removing them. */
export default function OfflineSection() {
  const state = useOffline()
  const [on, setOn] = useState(enabled)
  const [busy, setBusy] = useState(false)
  const [failed, setFailed] = useState(false)
  const [kept, setKept] = useState<{ cards: number; notes: number; images: number } | null>(null)
  useEffect(() => {
    if (available) contents().then(setKept).catch(() => {})
  }, [state.since, busy])
  if (!available) return null

  const change = async (next: boolean) => {
    setBusy(true)
    setFailed(false)
    try {
      if (next) {
        setOn(true)
        await switchOn()
      } else if (await switchOff()) setOn(false)
    } catch {
      setFailed(true)
    }
    setBusy(false)
  }

  return (
    <section className="set-section">
      <h2>{t('Ohne Verbindung lernen')}</h2>
      <Hint short={t('Karten und Notizen auch ohne Internet.')} full={t('Dieses Gerät behält eine Kopie: die Karten der nächsten 7 Tage und deine Notizen. Damit kannst du auch unterwegs lernen, lesen und Gedanken festhalten. Was du dabei tust, wird später gesendet.')} />
      <label className="gp-row clickable">
        <span>{t('Auf diesem Gerät aufheben')}</span>
        <input type="checkbox" className="switch" checked={on} disabled={busy} onChange={(e) => void change(e.target.checked)} />
      </label>
      {on && (
        <>
          {state.since > 0 && kept && (
            <p className="muted small">{busy ? t('Wird geholt…') : t('Karten: {cards} · Notizen: {notes} · Bilder: {images} · Stand: {when}', { ...kept, when: ago(state.since) })}</p>
          )}
          <p className="muted small">
            {canStartOffline()
              ? t('Lege Synapse auf den Home-Bildschirm. Dann öffnet es sich auch, wenn der Computer nicht erreichbar ist.')
              : t('Über http geht das nur, solange Synapse geöffnet bleibt. Damit es sich ohne Verbindung auch öffnen lässt, brauchst du eine Adresse mit https, zum Beispiel über Tailscale.')}
          </p>
          <p className="muted small">{t('Die Kopie ist nicht verschlüsselt. Beim Abmelden wird sie gelöscht.')}</p>
          <div className="set-row">
            <button className="btn" disabled={busy} onClick={() => void change(false)}>{t('Kopie löschen und ausschalten')}</button>
          </div>
        </>
      )}
      {failed && <p className="error-text">{t('Das hat nicht geklappt. Ist Synapse erreichbar, und erlaubt der Browser das Speichern?')}</p>}
    </section>
  )
}
