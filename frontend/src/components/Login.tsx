import { useState, type FormEvent } from 'react'
import { codeComplete, formatCode, login, pair } from '../auth'
import { t } from '../i18n'
import { StillWaiting } from '../offline/ui'

interface Props {
  /** A password is set; otherwise only a code from another device lets you in. */
  password: boolean
  error?: string
  onDone: () => void
}

export default function Login({ password, error: initial, onDone }: Props) {
  const [mode, setMode] = useState<'password' | 'code'>(password && !initial ? 'password' : 'code')
  const [value, setValue] = useState('')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState(initial)
  const byCode = mode === 'code'

  const submit = async (e: FormEvent) => {
    e.preventDefault()
    setBusy(true)
    setError(undefined)
    try {
      await (byCode ? pair(value) : login(value))
      onDone()
    } catch (err) {
      setError((err as Error).message)
      setBusy(false)
    }
  }

  const change = (next: 'password' | 'code') => {
    setMode(next)
    setValue('')
    setError(undefined)
  }

  return (
    <div className="login">
      <form className="login-card" onSubmit={submit}>
        <img src="/icon-192.png" alt="" width={52} height={52} />
        <h1>{byCode ? t('Mit Synapse verbinden') : t('Bei Synapse anmelden')}</h1>
        <p className="muted">
          {byCode
            ? t('Öffne Synapse auf einem Gerät, das schon verbunden ist: Einstellungen → Geräte → „Gerät verbinden“. Gib hier den Code ein, der dort steht.')
            : t('Gib das Passwort ein, das du für dieses Synapse festgelegt hast.')}
        </p>
        {byCode ? (
          <input
            key="code"
            className="text-input login-code"
            aria-label={t('Code')}
            placeholder="ABCD-2345"
            value={value}
            onChange={(e) => setValue(formatCode(e.target.value))}
            autoFocus
            autoComplete="one-time-code"
            autoCapitalize="characters"
            autoCorrect="off"
            spellCheck={false}
          />
        ) : (
          <input
            key="password"
            className="text-input"
            type="password"
            aria-label={t('Passwort')}
            placeholder={t('Passwort')}
            value={value}
            onChange={(e) => setValue(e.target.value)}
            autoFocus
            autoComplete="current-password"
          />
        )}
        {error && <p className="error-text" role="alert">{error}</p>}
        <button className="btn primary" disabled={busy || (byCode ? !codeComplete(value) : !value)}>
          {busy ? t('Einen Moment…') : byCode ? t('Verbinden') : t('Anmelden')}
        </button>
        {password && (
          <button type="button" className="md-link login-other" onClick={() => change(byCode ? 'password' : 'code')}>
            {byCode ? t('Mit Passwort anmelden') : t('Mit Code von einem anderen Gerät verbinden')}
          </button>
        )}
        <StillWaiting />
      </form>
    </div>
  )
}
