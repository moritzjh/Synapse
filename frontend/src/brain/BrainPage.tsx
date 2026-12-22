import { useBack } from '../back'
import MoreMenu from '../components/MoreMenu'
import { usePhone } from '../useMedia'
import { useEffect, useState } from 'react'
import { api } from '../api'
import { Icon } from '../components/Icons'
import { locale, t } from '../i18n'
import { brainApi, CATEGORY_HELP, CATEGORY_NAME, CATEGORY_ONE, countNotes, daysUntil, dueLabel, refreshBrain, useBrain, type Category, type Item } from './api'
import { CAPTURE_KEY, openCapture } from './Capture'

interface Props {
  onOpenFolder: (path: string) => void
  onInbox: () => void
  onSettings: () => void
  onChanged: () => Promise<void> | void
}

const dayFmt = new Intl.DateTimeFormat(locale, { day: 'numeric', month: 'long', year: 'numeric' })

/** Overview of the second brain: inbox, active projects, areas, resources, archive. */
export default function BrainPage({ onOpenFolder, onInbox, onSettings, onChanged }: Props) {
  const brain = useBrain()
  const [form, setForm] = useState<{ path?: string; name: string; goal: string; due: string } | null>(null)
  const [message, setMessage] = useState<{ text: string; undo?: () => Promise<unknown> } | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)
  const phone = usePhone()
  useBack(() => setForm(null), !!form)
  useEffect(() => void refreshBrain(), [])

  if (!brain.on)
    return (
      <div className="empty-state">
        <p>{t('Das zweite Gehirn ist ausgeschaltet.')}</p>
        <button className="btn" onClick={onSettings}>{t('Einstellungen')}</button>
      </div>
    )

  const run = async (job: () => Promise<void>) => {
    if (busy) return
    setBusy(true)
    setError(null)
    setMessage(null)
    try {
      await job()
      await Promise.all([refreshBrain(), onChanged()])
    } catch (e) {
      setError((e as Error).message)
    } finally {
      setBusy(false)
    }
  }
  const archive = (item: Item, kind: Category) =>
    run(async () => {
      const { path } = await brainApi.archive(item.path)
      setMessage({
        text: kind === 'projects' ? t('„{name}“ ist abgeschlossen und liegt im Archiv.', { name: item.name }) : t('„{name}“ liegt im Archiv.', { name: item.name }),
        undo: () => brainApi.reopen(path),
      })
    })
  const reopen = (item: Item) =>
    run(async () => {
      const { path } = await brainApi.reopen(item.path)
      setMessage({ text: t('„{name}“ ist wieder da.', { name: item.name }), undo: () => brainApi.archive(path) })
    })
  const save = () =>
    form &&
    run(async () => {
      if (form.path) await brainApi.updateProject({ path: form.path, goal: form.goal.trim(), due: form.due })
      else await brainApi.createProject({ name: form.name.trim(), goal: form.goal.trim(), due: form.due })
      setForm(null)
    })

  // what is due first comes first, projects without a date after them
  const projects = [...brain.projects].sort((a, b) => (a.due || '9999').localeCompare(b.due || '9999') || a.name.localeCompare(b.name))
  const waiting = brain.inbox.length
  // notes directly in the folder of a category would otherwise be missing from this page
  const loose = (kind: Category) => {
    const n = brain.loose[kind], folder = brain.homes[kind]
    return n > 0 && (
      <button className="link-btn brain-loose" onClick={() => onOpenFolder(folder)}>
        {n === 1 ? t('1 einzelne Notiz in „{folder}“', { folder }) : t('{n} einzelne Notizen in „{folder}“', { n, folder })}
      </button>
    )
  }

  return (
    <div className="scroll">
      <div className="page brain-page">
        <header className="brain-head">
          <h1 className="page-title">{t('Zweites Gehirn')}</h1>
          <button className="btn" title={CAPTURE_KEY} onClick={openCapture}><Icon name="plus" /> {t('Gedanke festhalten')}</button>
        </header>
        {message && (
          <div className="trash-message" role="status">
            {message.text}
            {message.undo && <button className="btn small" disabled={busy} onClick={() => { const undo = message.undo!; void run(async () => void (await undo())) }}>{t('Rückgängig')}</button>}
          </div>
        )}
        {error && <p className="error-text" role="alert">{error}</p>}

        <section className="brain-inbox">
          <Icon name="inbox" />
          <p>
            <b>{waiting === 0 ? t('Der Eingang ist leer') : waiting === 1 ? t('1 Notiz im Eingang') : t('{n} Notizen im Eingang', { n: waiting })}</b>
            <span>{waiting ? t('Entscheide für jede, wohin sie gehört.') : t('Hier landen deine Gedanken und Links.')}</span>
          </p>
          {waiting > 0 && <button className="btn primary" onClick={onInbox}>{t('Sortieren')}</button>}
        </section>

        <section className="brain-section">
          <div className="brain-title">
            <h2>{CATEGORY_NAME.projects}</h2>
            {!form && (phone
              ? <button className="icon-btn" title={t('Neues Projekt')} aria-label={t('Neues Projekt')} onClick={() => setForm({ name: '', goal: '', due: '' })}><Icon name="plus" /></button>
              : <button className="btn small" onClick={() => setForm({ name: '', goal: '', due: '' })}><Icon name="plus" /> {t('Neues Projekt')}</button>)}
          </div>
          {form && !form.path && <ProjectForm form={form} busy={busy} onChange={setForm} onSave={save} onCancel={() => setForm(null)} />}
          {projects.length === 0 && !form && <p className="brain-empty">{CATEGORY_HELP.projects}</p>}
          <ul className="brain-projects">
            {projects.map((p) => (
              <li key={p.path}>
                {form?.path === p.path ? (
                  <ProjectForm form={form} busy={busy} onChange={setForm} onSave={save} onCancel={() => setForm(null)} />
                ) : (
                  <>
                    <div className="brain-project">
                      <button className="brain-name" onClick={() => onOpenFolder(p.path)}>{p.name}</button>
                      {p.goal && <p>{p.goal}</p>}
                      <small>
                        {p.due && <span className={daysUntil(p.due) < 0 ? 'late' : daysUntil(p.due) <= 7 ? 'soon' : ''} title={dayFmt.format(new Date(p.due + 'T12:00'))}>{dueLabel(p.due)}</span>}
                        <span>{countNotes(p.notes)}</span>
                      </small>
                    </div>
                    {phone ? (
                      <MoreMenu label={t('Mehr zu „{title}“', { title: p.name })} items={[
                        { icon: 'edit', label: t('Ziel und Datum ändern'), run: () => setForm({ path: p.path, name: p.name, goal: p.goal ?? '', due: p.due ?? '' }) },
                        { icon: 'archive', label: t('Abschließen'), run: () => void archive(p, 'projects') },
                      ]} />
                    ) : <><button className="icon-btn" title={t('Ziel und Datum ändern')} aria-label={t('Ziel und Datum von „{name}“ ändern', { name: p.name })} onClick={() => setForm({ path: p.path, name: p.name, goal: p.goal ?? '', due: p.due ?? '' })}><Icon name="edit" /></button>
                    <button className="btn small" disabled={busy} title={t('Verschiebt den Ordner ins Archiv')} onClick={() => archive(p, 'projects')}>{t('Abschließen')}</button></>}
                  </>
                )}
              </li>
            ))}
          </ul>
          {loose('projects')}
        </section>

        {(['areas', 'resources'] as const).map((kind) => (
          <section className="brain-section" key={kind}>
            <div className="brain-title"><h2>{CATEGORY_NAME[kind]}</h2><AddFolder kind={kind} home={brain.homes[kind]} onAdd={(path) => run(async () => void (await api.createFolder(path)))} /></div>
            {brain[kind].length === 0 && <p className="brain-empty">{CATEGORY_HELP[kind]}</p>}
            <ul className="brain-list">
              {brain[kind].map((i) => (
                <li key={i.path}>
                  <button className="brain-name" onClick={() => onOpenFolder(i.path)}><Icon name="folder" /> <span>{i.name}</span> <small>{countNotes(i.notes)}</small></button>
                  <button className="icon-btn" disabled={busy} title={t('Ins Archiv')} aria-label={t('„{name}“ ins Archiv', { name: i.name })} onClick={() => archive(i, kind)}><Icon name="archive" /></button>
                </li>
              ))}
            </ul>
            {loose(kind)}
          </section>
        ))}

        <details className="brain-section">
          <summary>{CATEGORY_NAME.archive} <span className="muted">{brain.archive.length || ''}</span></summary>
          {brain.archive.length === 0 && <p className="brain-empty">{CATEGORY_HELP.archive}</p>}
          <ul className="brain-list">
            {[...brain.archive].sort((a, b) => (b.at ?? 0) - (a.at ?? 0) || a.name.localeCompare(b.name)).map((i) => (
              <li key={i.path}>
                <button className="brain-name" onClick={() => onOpenFolder(i.path)}><Icon name="folder" /> <span>{i.name}</span> <small>{countNotes(i.notes)}</small></button>
                <button className="btn small" disabled={busy} onClick={() => reopen(i)}>{t('Wieder aufnehmen')}</button>
              </li>
            ))}
          </ul>
          {loose('archive')}
        </details>

        <p className="brain-foot">
          <button className="link-btn" onClick={onSettings}>{t('Vorhandene Ordner zuordnen')}</button>
        </p>
      </div>
    </div>
  )

}

type Form = { path?: string; name: string; goal: string; due: string }

function ProjectForm({ form, busy, onChange, onSave, onCancel }: { form: Form; busy: boolean; onChange: (f: Form) => void; onSave: () => void; onCancel: () => void }) {
  return (
    <form
      className="brain-form"
      onSubmit={(e) => { e.preventDefault(); onSave() }}
      onKeyDown={(e) => e.key === 'Escape' && onCancel()}
    >
      {!form.path && (
        <label className="field">{t('Name')}<input type="text" autoFocus maxLength={200} value={form.name} placeholder={t('Referat Fotosynthese')} onChange={(e) => onChange({ ...form, name: e.target.value })} /></label>
      )}
      <label className="field">{t('Woran erkennst du, dass es fertig ist?')}<input type="text" autoFocus={!!form.path} maxLength={500} value={form.goal} placeholder={t('10 Minuten Vortrag mit Handout')} onChange={(e) => onChange({ ...form, goal: e.target.value })} /></label>
      <label className="field brain-due">{t('Bis wann? (freiwillig)')}<input type="date" value={form.due} onChange={(e) => onChange({ ...form, due: e.target.value })} /></label>
      <div className="set-row">
        <button className="btn primary" disabled={busy || (!form.path && !form.name.trim())}>{form.path ? t('Speichern') : t('Projekt anlegen')}</button>
        <button type="button" className="btn ghost" onClick={onCancel}>{t('Abbrechen')}</button>
      </div>
    </form>
  )
}

function AddFolder({ kind, home, onAdd }: { kind: 'areas' | 'resources'; home: string; onAdd: (path: string) => void }) {
  const [name, setName] = useState<string | null>(null)
  const phone = usePhone()
  const label = kind === 'areas' ? t('Neuer Bereich') : t('Neue Ressource')
  if (name === null && phone) return <button className="icon-btn" title={label} aria-label={label} onClick={() => setName('')}><Icon name="plus" /></button>
  if (name === null) return <button className="btn small" onClick={() => setName('')}><Icon name="plus" /> {label}</button>
  const add = () => {
    if (name.trim()) onAdd(`${home}/${name.trim().replace(/\//g, '-')}`)
    setName(null)
  }
  return (
    <form className="brain-add" onSubmit={(e) => { e.preventDefault(); add() }}>
      <input className="text-input" autoFocus maxLength={200} value={name} aria-label={label} placeholder={t('{kind} – Name', { kind: CATEGORY_ONE[kind] })} onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.key === 'Escape' && setName(null)} />
      <button className="btn small primary" disabled={!name.trim()}>{t('Anlegen')}</button>
      <button type="button" className="btn small ghost" onClick={() => setName(null)}>{t('Abbrechen')}</button>
    </form>
  )
}
