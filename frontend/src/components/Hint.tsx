import { useState } from 'react'
import { t } from '../i18n'

/** One short sentence; the whole explanation comes in its place when somebody wants it. */
export default function Hint({ short, full }: { short: string; full: string | string[] }) {
  const [open, setOpen] = useState(false)
  if (!open)
    return (
      <p className="muted hint">
        {short} <button type="button" className="link-btn" aria-expanded={false} onClick={() => setOpen(true)}>{t('Mehr')}</button>
      </p>
    )
  return <div className="hint open">{[full].flat().map((p) => <p key={p} className="muted">{p}</p>)}</div>
}
