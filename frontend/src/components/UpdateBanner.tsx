import { useState } from 'react'
import { t } from '../i18n'
import { canInstall, dismiss, installUpdate, manualHint, useUpdateCheck, type Release, type UpdateInfo } from '../update'

/** Thin bar at the top when a newer version is out (only if update checks are on). */
export default function UpdateBanner() {
  const state = useUpdateCheck()
  const [hidden, setHidden] = useState('')
  if (!state || hidden === state.release.version) return null
  return (
    <div className="update-bar">
      <span>{t('Synapse {v} ist verfügbar.', { v: state.release.version })}</span>
      <UpdateActions release={state.release} info={state.info} />
      <button
        className="update-close"
        title={t('Später')}
        onClick={() => {
          dismiss(state.release.version)
          setHidden(state.release.version)
        }}
      >
        ×
      </button>
    </div>
  )
}

/** "Update now" in the desktop app, otherwise a download link or the update command. */
export function UpdateActions({ release, info }: { release: Release; info: UpdateInfo }) {
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const hint = manualHint(info)
  return (
    <span className="update-actions">
      {canInstall(release) ? (
        <button
          className="btn primary small"
          disabled={busy}
          onClick={async () => {
            setBusy(true)
            setError(null)
            try {
              await installUpdate(release) // the app closes and restarts
            } catch (e) {
              setError((e as Error).message)
              setBusy(false)
            }
          }}
        >
          {busy ? t('Wird installiert…') : t('Jetzt aktualisieren')}
        </button>
      ) : hint ? (
        <code className="update-cmd">{hint}</code>
      ) : (
        <a className="btn primary small" href={release.page} target="_blank" rel="noreferrer">
          {t('Herunterladen')}
        </a>
      )}
      <a href={release.page} target="_blank" rel="noreferrer">
        {t('Was ist neu?')}
      </a>
      {busy && <span className="muted small">{t('Synapse startet danach neu.')}</span>}
      {error && <span className="error-text small">{error}</span>}
    </span>
  )
}
