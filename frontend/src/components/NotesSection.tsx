import { useState } from 'react'
import { t } from '../i18n'

export interface NoteFolders {
  daily_folder: string
}

/** Settings: where daily notes are kept. */
export default function NotesSection({ data, onSave }: { data: NoteFolders; onSave: (patch: Partial<NoteFolders>) => Promise<NoteFolders> }) {
  const [folder, setFolder] = useState(data.daily_folder)
  const [state, setState] = useState<{ kind: 'saved' | 'error'; msg: string } | null>(null)
  const save = async () => {
    try {
      const next = await onSave({ daily_folder: folder })
      setFolder(next.daily_folder)
      setState({ kind: 'saved', msg: t('Gespeichert') })
    } catch (e) {
      setState({ kind: 'error', msg: (e as Error).message })
    }
  }
  return (
    <section className="set-section">
      <h2>{t('Tagesnotizen')}</h2>
      <p className="muted">{t('„Heute“ öffnet die Notiz des Tages oder legt sie an, benannt nach dem Datum (2026-12-21), so wie in Obsidian.')}</p>
      <div className="set-grid">
        <label className="field">
          {t('Ordner für Tagesnotizen')}
          <input className="text-input" value={folder} maxLength={200} placeholder={t('Tagebuch')} onChange={(e) => { setFolder(e.target.value); setState(null) }} />
        </label>
      </div>
      <div className="set-row">
        <button className="btn primary" disabled={folder === data.daily_folder} onClick={save}>{t('Speichern')}</button>
        {state && <span className={`set-state ${state.kind}`}>{state.msg}</span>}
      </div>
    </section>
  )
}
