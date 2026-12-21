import { useState } from 'react'
import { titleOf, type Tree } from '../api'
import { t } from '../i18n'
import { addStarters, templatesOf } from './templates'

export interface NoteFolders {
  daily_folder: string
  /** path of the template for daily notes, '' = none */
  daily_template: string
  template_folder: string
}

interface Props {
  data: NoteFolders
  tree: Tree
  onSave: (patch: Partial<NoteFolders>) => Promise<NoteFolders>
  onChanged: () => void
}

/** Settings: daily notes and templates. */
export default function NotesSection({ data, tree, onSave, onChanged }: Props) {
  const [form, setForm] = useState(data)
  const [state, setState] = useState<{ kind: 'saved' | 'error'; msg: string } | null>(null)
  const [starters, setStarters] = useState<string | null>(null)
  const templates = templatesOf(tree)
  const change = (patch: Partial<NoteFolders>) => {
    setForm({ ...form, ...patch })
    setState(null)
  }
  const save = async () => {
    const clean = (s: string) => s.trim().replace(/^\/+|\/+$/g, '')
    const folders = form.template_folder.trim() ? [clean(form.template_folder)] : ['Vorlagen', 'Templates']
    if (folders.some((f) => (clean(form.daily_folder) + '/').startsWith(f + '/')))
      return setState({ kind: 'error', msg: t('Tagesnotizen brauchen einen anderen Ordner als Vorlagen.') })
    try {
      setForm(await onSave(form))
      setState({ kind: 'saved', msg: t('Gespeichert') })
    } catch (e) {
      setState({ kind: 'error', msg: (e as Error).message })
    }
  }
  const add = async () => {
    try {
      const n = await addStarters(tree)
      setStarters(n ? t('{n} Vorlagen angelegt', { n }) : t('Alle Beispiele sind schon da'))
    } catch (e) {
      setStarters((e as Error).message)
    }
    onChanged()
  }
  const missing = form.daily_template !== '' && !templates.some((n) => n.path === form.daily_template)
  const same = (Object.keys(form) as (keyof NoteFolders)[]).every((k) => form[k] === data[k])
  return (
    <section className="set-section">
      <h2>{t('Tagesnotizen und Vorlagen')}</h2>
      <p className="muted">{t('„Heute“ öffnet die Notiz des Tages oder legt sie an, benannt nach dem Datum (2026-12-21), so wie in Obsidian.')}</p>
      <div className="set-grid">
        <label className="field">
          {t('Ordner für Tagesnotizen')}
          <input className="text-input" value={form.daily_folder} maxLength={200} placeholder={t('Tagebuch')} onChange={(e) => change({ daily_folder: e.target.value })} />
        </label>
        <label className="field">
          {t('Vorlage für Tagesnotizen')}
          <select className="text-input" value={form.daily_template} onChange={(e) => change({ daily_template: e.target.value })}>
            <option value="">{t('Keine')}</option>
            {missing && <option value={form.daily_template}>{t('{name} (nicht gefunden)', { name: form.daily_template.replace(/\.md$/, '') })}</option>}
            {templates.map((n) => <option key={n.id} value={n.path}>{titleOf(n.title)}</option>)}
          </select>
        </label>
      </div>
      <p className="muted template-help">{t('Jede Notiz im Vorlagen-Ordner ist eine Vorlage. Du fügst sie mit / in eine Notiz ein oder wählst sie bei einer neuen, leeren Notiz. {{date}}, {{time}} und {{title}} werden dabei ersetzt.')}</p>
      <div className="set-grid">
        <label className="field">
          {t('Ordner für Vorlagen')}
          <input className="text-input" value={form.template_folder} maxLength={200} placeholder={t('Vorlagen')} onChange={(e) => change({ template_folder: e.target.value })} />
        </label>
      </div>
      <div className="set-row">
        <button className="btn primary" disabled={same} onClick={save}>{t('Speichern')}</button>
        <button className="btn" onClick={add}>{t('Beispiel-Vorlagen anlegen')}</button>
        {state && <span className={`set-state ${state.kind}`}>{state.msg}</span>}
        {!state && starters && <span className="set-state">{starters}</span>}
      </div>
    </section>
  )
}
