import { useState } from 'react'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { PROVIDERS, kindOf, switchAi, useAi } from './client'

let open: (() => void) | null = null
/** The app tells how its settings are opened. */
export const onAiSettings = (f: () => void) => void (open = f)

/** What went wrong with the AI, in plain words, with what helps. `retry` runs the same thing again, `here` is the settings page itself. */
export default function AiProblem({ message, retry, onClose, here }: { message: string; retry?: () => void; onClose?: () => void; here?: boolean }) {
  const ai = useAi()
  const [busy, setBusy] = useState(false)
  const [failed, setFailed] = useState('')
  const kind = kindOf(message)
  if (!kind || !ai) return (
    <p className="error-text ai-problem-plain" role="alert">{message}{onClose && <button type="button" className="icon-btn" aria-label={t('Ausblenden')} onClick={onClose}><Icon name="x" /></button>}</p>
  )
  const provider = PROVIDERS[ai.provider as keyof typeof PROVIDERS]
  const others = (ai.saved ?? []).filter((s) => PROVIDERS[s.provider])
  // Another AI helps against everything but a refusal or a text that is too long.
  const change = !here && kind !== 'declined' && kind !== 'long'
  return (
    <div className={`ai-problem ${kind}`} role="alert">
      <div className="ai-problem-text">
        <b>{message}</b>
        {onClose && <button type="button" className="icon-btn" aria-label={t('Ausblenden')} onClick={onClose}><Icon name="x" /></button>}
      </div>
      {kind === 'credit' && !here && <p>{t('Deine Notizen, Karten und die Suche funktionieren ohne KI weiter.')}</p>}
      <div className="set-row">
        {kind === 'credit' && provider.billingUrl && <a className="btn primary small" href={provider.billingUrl} target="_blank" rel="noreferrer">{t('Guthaben aufladen')}</a>}
        {change && others.map((s) => (
          <button
            key={s.provider} type="button" className="btn small" disabled={busy}
            onClick={async () => {
              setBusy(true)
              setFailed('')
              try {
                await switchAi(s.provider)
                if (retry) retry()
                else onClose?.()
              } catch (e) {
                setFailed((e as Error).message)
              } finally {
                setBusy(false)
              }
            }}
          >
            {t('Weiter mit {name}', { name: t(PROVIDERS[s.provider].label) })}
          </button>
        ))}
        {retry && kind !== 'credit' && kind !== 'key' && kind !== 'model' && kind !== 'long' && <button type="button" className="btn small" disabled={busy} onClick={retry}>{t('Noch einmal')}</button>}
        {change && <button type="button" className="btn small ghost" onClick={() => open?.()}>{kind === 'credit' ? t('Andere KI wählen') : t('KI-Einstellungen')}</button>}
      </div>
      {failed && <p className="error-text">{failed}</p>}
    </div>
  )
}
