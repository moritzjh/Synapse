import { usePhone } from '../useMedia'
import MoreMenu from './MoreMenu'
import Hint from './Hint'
import { TABS, type SettingsTab } from './settingsTabs'
import { useEffect, useState } from 'react'
import OcrSection from '../ocr/OcrSection'
import ModelSection from './ModelSection'
import DevicesSection from './DevicesSection'
import SyncSection from '../sync/SyncSection'
import { useSyncAttention } from '../sync/api'
import SharesSection from '../publish/SharesSection'
import { getSession, logout } from '../auth'
import BrainSection from '../brain/BrainSection'
import NotesSection, { type NoteFolders } from './NotesSection'
import type { Tree } from '../api'
import { allAreasShown, showAllAreas, useAreas } from './areas'
import { Icon } from './Icons'
import OfflineSection from '../offline/OfflineSection'
import BackupSection from '../backups/BackupSection'
import { lang, setLang, t } from '../i18n'
import { checkForUpdate, type Release, type UpdateInfo } from '../update'
import { UpdateActions } from './UpdateBanner'
import { chat, isReady, PROVIDERS, setAiConfig, type AiConfig, type Provider, kindOf } from '../ai/client'
import AiProblem from '../ai/Problem'

interface SettingsData {
  version: string
  desktop: boolean
  /** This is a connected device: it can use everything, but not change how the computer is set up. */
  remote?: boolean
  vault: { path: string; locked: boolean; recent: string[] }
  study: { new_cards_per_day: number; desired_retention: number }
  ai: AiConfig
  notes: NoteFolders
  semantic: { enabled: boolean; model: string }
  files?: { settings: string; database: string }
  update: UpdateInfo
  restart?: boolean
}

async function save(patch: object): Promise<SettingsData> {
  const res = await fetch('/api/settings', { method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(patch) })
  const body = await res.json().catch(() => ({}))
  if (!res.ok) throw new Error(body.error ?? res.statusText)
  return body
}

/** After a vault switch the server restarts on the same port – wait, then reload the app. */
async function waitForRestart() {
  await new Promise((r) => setTimeout(r, 800))
  for (let i = 0; i < 60; i++) {
    try {
      if ((await fetch('/api/status')).ok) break
    } catch {
      /* still restarting */
    }
    await new Promise((r) => setTimeout(r, 500))
  }
  location.reload()
}


export default function Settings({ tab: first, phone, onTab, tree, onChanged, onImport, onOpenNote, onOpenCanvas }: { tab?: SettingsTab; phone: boolean; onTab: (tab: SettingsTab) => void; tree: Tree; onChanged: () => void; onImport: () => void; onOpenNote: (id: number) => void; onOpenCanvas: (path: string) => void }) {
  const [data, setData] = useState<SettingsData | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [manage, setManage] = useState(false)
  const attention = useSyncAttention()
  const [picked, setTab] = useState(first)

  useEffect(() => {
    getSession().then((s) => setManage(s.manage)).catch(() => {})
    fetch('/api/settings')
      .then((r) => r.json())
      .then(setData)
      .catch((e) => setError((e as Error).message))
  }, [])

  if (!data) return <div className="scroll"><div className="page">{error && <p className="error-text">{error}</p>}</div></div>

  // a connected device sees only what it may change
  const tabs = TABS.filter(([id]) => (id === 'devices' ? manage : id !== 'ai' || !data.remote))
  const wanted = picked ?? (attention ? 'devices' : 'general')
  const tab = tabs.some(([id]) => id === wanted) ? wanted : 'general'

  if (phone && !picked)
    return (
      <div className="scroll">
        <div className="page settings-page">
          <ul className="set-index">
            {tabs.map(([id, name]) => (
              <li key={id}><button onClick={() => onTab(id)}>{t(name)}{id === 'devices' && attention && <span className="nav-dot" />}<Icon name="chevron" /></button></li>
            ))}
          </ul>
        </div>
      </div>
    )

  return (
    <div className="scroll">
      <div className="page settings-page">
        <h1>{phone ? t(tabs.find(([id]) => id === tab)![1]) : t('Einstellungen')}</h1>
        {!phone && <div className="set-tabs" role="tablist" aria-label={t('Einstellungen')}>
          {tabs.map(([id, name]) => (
            <button key={id} role="tab" aria-selected={tab === id} onClick={() => setTab(id)}>{t(name)}</button>
          ))}
        </div>}
        {tab === 'general' && <>
        {data.remote ? <RemoteSection /> : <VaultSection data={data} />}
        <OfflineSection />
        {!data.remote && <BackupSection onRestart={waitForRestart} />}
        <section className="set-section">
          <h2>{t('Sprache')}</h2>
          <div className="seg">
            {(['de', 'en'] as const).map((l) => (
              <button key={l} className={lang === l ? 'on' : ''} onClick={() => lang !== l && setLang(l)}>
                {l === 'de' ? 'Deutsch' : 'English'}
              </button>
            ))}
          </div>
        </section>
        <MenuSection />
        <section className="set-section">
          <h2>{t('Importieren')}</h2>
          <p className="muted">{t('Aus Anki, Quizlet, Notion, Obsidian, Word und mehr.')}</p>
          <button className="btn" onClick={onImport}><Icon name="import" /> {t('Import öffnen')}</button>
        </section>
        {!data.remote && <UpdatesSection data={data} onSaved={setData} />}
        <section className="set-section set-info">
          <h2>{t('Über')}</h2>
          <p className="muted">Synapse {data.version}{data.desktop ? ' · Desktop' : ''}</p>
          <details><summary>{t('Technische Angaben')}</summary><dl>
            <dt>{t('Lokales Modell')}</dt><dd>{data.semantic.enabled ? data.semantic.model : t('keins (semantische Links aus)')}</dd>
            {data.files && <>
              <dt>{t('Datenbank')}</dt><dd className="mono">{data.files.database}</dd>
              <dt>{t('Einstellungsdatei')}</dt><dd className="mono">{data.files.settings}</dd>
            </>}
          </dl></details>
        </section>
        </>}
        {tab === 'learn' && <>
        <StudySection data={data} onSaved={setData} />
        <NotesSection data={data.notes} tree={tree} onChanged={onChanged} onSave={async (notes) => { const next = await save({ notes }); setData(next); onChanged(); return next.notes }} />
        <BrainSection tree={tree} onChanged={onChanged} />
        </>}
        {tab === 'devices' && <>
        <DevicesSection />
        <SyncSection onOpenNote={onOpenNote} onOpenCanvas={onOpenCanvas} />
        <SharesSection notes={tree.notes} />
        </>}
        {tab === 'ai' && <>
        <AiSection data={data} onSaved={setData} />
        <ModelSection />
        <OcrSection />
        <section className="set-section">
          <h2>{t('Für KI-Apps (MCP)')}</h2>
          <p className="muted">{t('Mit dieser Adresse können Claude & Co. deine Notizen lesen:')}</p>
          <code className="set-code">{`${location.origin}/mcp`}</code>
        </section>
        </>}
      </div>
    </div>
  )
}

function RemoteSection() {
  const [error, setError] = useState<string | null>(null)
  return (
    <section className="set-section">
      <h2>{t('Verbunden mit deinem Computer')}</h2>
      <p className="muted">{t('Notizordner, KI und Geräte stellst du am Computer ein.')}</p>
      <button className="btn" onClick={() => logout().catch((e) => setError((e as Error).message))}>{t('Dieses Gerät abmelden')}</button>
      {error && <p className="error-text">{error}</p>}
    </section>
  )
}

/** Only while something is still hidden. */
function MenuSection() {
  const areas = useAreas()
  if (allAreasShown(areas)) return null
  return (
    <section className="set-section">
      <h2>{t('Menü')}</h2>
      <p className="muted">{t('Weitere Bereiche erscheinen, sobald du genug Notizen hast.')}</p>
      <button className="btn" onClick={showAllAreas}>{t('Jetzt schon alles zeigen')}</button>
    </section>
  )
}

function VaultSection({ data }: { data: SettingsData }) {
  const [editing, setEditing] = useState(false)
  const [path, setPath] = useState(data.vault.path)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)

  const apply = async (p: string) => {
    setBusy(true)
    setError(null)
    try {
      const res = await save({ vault: p })
      if (res.restart) await waitForRestart()
      else setEditing(false)
    } catch (e) {
      setError((e as Error).message)
    } finally {
      setBusy(false)
    }
  }

  return (
    <section className="set-section">
      <h2>{t('Notizordner')}</h2>
      <Hint short={t('Hier liegen alle deine Notizen.')} full={t('Hier liegen deine Notizen als normale Dateien (Markdown). Der Lernstand liegt im Unterordner .synapse. Wenn du den ganzen Ordner kopierst, hast du alles. Liegt er in Syncthing, iCloud oder OneDrive, öffne Synapse immer nur auf einem Gerät gleichzeitig und warte, bis alles übertragen ist, sonst kann der Lernstand beschädigt werden.')} />
      <div className="set-row">
        <code className="set-code grow">{data.vault.path}</code>
        {!data.vault.locked && !editing && <button className="btn" onClick={() => setEditing(true)}>{t('Wechseln…')}</button>}
      </div>
      {data.vault.locked && <p className="muted small">{t('Festgelegt über SYNAPSE_VAULT / SYNAPSE_DB (z. B. in Docker). Zum Wechseln dort ändern.')}</p>}
      {editing && (
        <div className="vault-picker">
          <FolderBrowser start={data.vault.path} value={path} onChange={setPath} />
          <div className="set-row">
            <input className="text-input grow" value={path} onChange={(e) => setPath(e.target.value)} spellCheck={false} aria-label={t('Ordner')} />
            <button className="btn primary" disabled={busy || !path.trim()} onClick={() => apply(path)}>{busy ? t('Wechselt…') : t('Diesen Ordner öffnen')}</button>
            <button className="btn ghost" onClick={() => { setEditing(false); setPath(data.vault.path) }}>{t('Abbrechen')}</button>
          </div>
          <p className="muted small">{t('Auch ein Obsidian-Vault funktioniert.')}</p>
        </div>
      )}
      {!editing && data.vault.recent.length > 0 && !data.vault.locked && (
        <div className="recent-vaults">
          <span className="muted small">{t('Zuletzt:')}</span>
          {data.vault.recent.map((r) => (
            <button key={r} className="chip-btn" disabled={busy} title={r} onClick={() => apply(r)}>
              <Icon name="folder" /> {r.split(/[\\/]/).filter(Boolean).pop()}
            </button>
          ))}
        </div>
      )}
      {error && <p className="error-text">{error}</p>}
    </section>
  )
}

interface DirList {
  path: string
  parent: string | null
  home: string
  dirs: { name: string; vault: boolean }[]
}

function FolderBrowser({ start, value, onChange }: { start: string; value: string; onChange: (p: string) => void }) {
  const [list, setList] = useState<DirList | null>(null)
  const [error, setError] = useState<string | null>(null)
  const sep = value.includes('\\') && !value.includes('/') ? '\\' : '/'

  const open = async (p: string) => {
    try {
      const res = await fetch(`/api/fs/dirs?path=${encodeURIComponent(p)}`)
      const body = await res.json()
      if (!res.ok) throw new Error(body.error)
      setList(body)
      setError(null)
    } catch (e) {
      setError((e as Error).message)
    }
  }
  useEffect(() => {
    const parent = start.replace(/[\\/][^\\/]+[\\/]?$/, '')
    open(parent || start)
  }, [start])

  if (!list) return error ? <p className="error-text">{error}</p> : null
  const join = (name: string) => (list.path.endsWith(sep) ? list.path + name : list.path + sep + name)
  return (
    <div className="folder-browser">
      <div className="fb-bar">
        <button className="icon-btn" disabled={!list.parent} title={t('Übergeordneter Ordner')} onClick={() => list.parent && open(list.parent)}><Icon name="back" /></button>
        <button className="btn ghost small" onClick={() => open(list.home)}>~</button>
        <span className="mono fb-path" title={list.path}>{list.path}</span>
        <button className="btn ghost small" onClick={() => onChange(join(t('Meine Notizen')))}>+ {t('Neuer Ordner')}</button>
      </div>
      <ul>
        {list.dirs.length === 0 && <li className="muted">{t('Keine Unterordner')}</li>}
        {list.dirs.map((d) => (
          <li key={d.name}>
            <button className={value === join(d.name) ? 'on' : ''} onClick={() => onChange(join(d.name))} onDoubleClick={() => open(join(d.name))}>
              <Icon name="folder" /> {d.name}
              {d.vault && <span className="fb-tag">{t('Notizordner')}</span>}
            </button>
            <button className="icon-btn fb-in" title={t('Öffnen')} onClick={() => open(join(d.name))}><Icon name="chevron" /></button>
          </li>
        ))}
      </ul>
    </div>
  )
}

const PROVIDER_ORDER: Provider[] = ['anthropic', 'openai', 'gemini', 'openrouter', 'mistral', 'ollama', 'custom']

function AiSection({ data, onSaved }: { data: SettingsData; onSaved: (d: SettingsData) => void }) {
  const [cfg, setCfg] = useState({ provider: data.ai.provider, model: data.ai.model, base_url: data.ai.base_url })
  const [newKey, setNewKey] = useState('') // write-only: the saved key is never sent to the browser
  const [state, setState] = useState<{ kind: 'idle' | 'saved' | 'testing' | 'ok' | 'error'; msg?: string }>({ kind: 'idle' })
  const phone = usePhone()
  const info = cfg.provider ? PROVIDERS[cfg.provider] : null
  const providerChanged = cfg.provider !== data.ai.provider
  // a key belongs to its provider; the one of another provider is kept until its turn comes again
  const kept = data.ai.saved?.find((s) => s.provider === cfg.provider)
  // … and to the server it was entered for: with another address the server forgets it
  const server = (url: string) => (url || info?.baseUrl || '').match(/^\w+:\/\/[^/?#]*/)?.[0].toLowerCase()
  const hasKey = providerChanged ? !!kept : data.ai.has_key && server(cfg.base_url) === server(data.ai.base_url)
  const dirty = providerChanged || cfg.model !== data.ai.model || cfg.base_url !== data.ai.base_url || !!newKey.trim()
  const ready = isReady({ ...cfg, has_key: hasKey || !!newKey.trim(), key_hint: '' })

  const set = (patch: Partial<typeof cfg>) => {
    setCfg((c) => ({ ...c, ...patch }))
    setState({ kind: 'idle' })
  }
  const persist = async (patch: object) => {
    const res = await save({ ai: patch })
    onSaved(res)
    setAiConfig(res.ai)
    setNewKey('')
    return res
  }
  const saveAll = () => persist({ ...cfg, key: newKey })
  const removeKey = () => void persist({ clear_key: true }).then(() => setState({ kind: 'saved' }))
  const turnOff = () => {
    setCfg({ provider: '', base_url: '', model: '' })
    void persist(null as unknown as object).then(() => setState({ kind: 'saved' }))
  }
  const test = async () => {
    setState({ kind: 'testing' })
    try {
      if (dirty) await saveAll()
      const reply = await chat({ system: 'You are a connection test.', messages: [{ role: 'user', content: 'Reply with the single word OK.' }], maxTokens: 400 }, () => {})
      setState({ kind: 'ok', msg: reply.trim().slice(0, 60) })
    } catch (e) {
      setState({ kind: 'error', msg: (e as Error).message })
    }
  }

  return (
    <section className="set-section">
      <h2>{t('KI-Assistent')} <span className="opt-tag">{t('optional')}</span></h2>
      <Hint short={t('Eine KI hilft beim Lernen, mit deinem eigenen Schlüssel.')} full={[t('Mit eigenem API-Schlüssel hilft eine KI direkt beim Lernen: Antworten für Karteikarten vorschlagen, Karten und markierten Text erklären, Fragen zur Notiz beantworten und die Notiz auf Wunsch überarbeiten. Ohne Schlüssel bleibt alles lokal und es gibt keine KI-Knöpfe.'), t('Anfragen gehen über Synapse direkt zum gewählten Anbieter, mit dem Text, um den es gerade geht (die Notiz oder Karte). Sonst wird nichts gesendet.')]} />
      <div className="set-grid">
        <label className="field">
          {t('Anbieter')}
          <select value={cfg.provider} onChange={(e) => set({ provider: e.target.value as Provider | '', model: '', base_url: '' })}>
            <option value="">{t('Aus')}</option>
            {PROVIDER_ORDER.map((p) => (
              <option key={p} value={p}>{t(PROVIDERS[p].label)}</option>
            ))}
          </select>
        </label>
        {info && (
          <label className="field">
            {t('Modell')}
            <input className="text-input" value={cfg.model} placeholder={info.model || t('Modellname')} onChange={(e) => set({ model: e.target.value })} spellCheck={false} />
          </label>
        )}
        {info && (info.needsKey || cfg.provider === 'custom') && (
          <label className="field wide">
            {t('API-Schlüssel')}
            <span className="key-row">
              <input
                className="text-input grow"
                type="password"
                value={newKey}
                autoComplete="new-password"
                spellCheck={false}
                placeholder={hasKey ? t('Gespeichert (endet auf {hint})', { hint: (providerChanged ? kept?.key_hint : data.ai.key_hint) || '••••' }) : info.needsKey ? t('Schlüssel einfügen') : t('falls nötig')}
                onChange={(e) => { setNewKey(e.target.value); setState({ kind: 'idle' }) }}
              />
              {hasKey && !providerChanged && !phone && (
                <button className="btn ghost" type="button" onClick={removeKey}>{t('Entfernen')}</button>
              )}
            </span>
            <span className="muted small">
              {t('Wird verschlüsselt gespeichert und nie wieder angezeigt.')}{' '}
              {info.keyUrl && <a href={info.keyUrl} target="_blank" rel="noreferrer">{t('Schlüssel erstellen →')}</a>}
            </span>
          </label>
        )}
        {info && (cfg.provider === 'custom' || cfg.provider === 'ollama' || cfg.base_url) && (
          <label className="field wide">
            {t('Adresse (Base URL)')}
            <input className="text-input" value={cfg.base_url} placeholder={info.baseUrl} onChange={(e) => set({ base_url: e.target.value })} spellCheck={false} />
          </label>
        )}
      </div>
      {cfg.provider === 'ollama' && <p className="muted small">{t('Lade das Modell vorher: ollama pull {model}', { model: cfg.model || info?.model || '' })}</p>}
      <div className="set-row">
        <button className="btn primary" disabled={!dirty} onClick={() => saveAll().then(() => setState({ kind: 'saved' })).catch((e) => setState({ kind: 'error', msg: (e as Error).message }))}>{t('Speichern')}</button>
        {ready && <button className="btn" disabled={state.kind === 'testing'} onClick={test}>{state.kind === 'testing' ? t('Teste…') : t('Verbindung testen')}</button>}
        {data.ai.provider && phone && (
          <MoreMenu items={[
            hasKey && !providerChanged && { icon: 'x', label: t('Schlüssel entfernen'), run: removeKey },
            { icon: 'trash', label: t('KI ausschalten'), danger: true, run: turnOff },
          ]} />
        )}
        {data.ai.provider && !phone && (
          <button
            className="btn ghost danger"
            onClick={turnOff}
          >
            {t('KI ausschalten')}
          </button>
        )}
        <span className={`set-state ${state.kind}`}>
          {state.kind === 'saved' && t('Gespeichert')}
          {state.kind === 'ok' && `✓ ${t('Verbunden')}${state.msg ? ` – „${state.msg}“` : ''}`}
          {state.kind === 'error' && !kindOf(state.msg ?? '') && state.msg}
        </span>
      </div>
      {state.kind === 'error' && kindOf(state.msg ?? '') && <AiProblem message={state.msg!} retry={test} here />}
    </section>
  )
}

function StudySection({ data, onSaved }: { data: SettingsData; onSaved: (d: SettingsData) => void }) {
  const [perDay, setPerDay] = useState(data.study.new_cards_per_day)
  const [retention, setRetention] = useState(Math.round(data.study.desired_retention * 100))
  const [saved, setSaved] = useState(false)
  const dirty = perDay !== data.study.new_cards_per_day || retention !== Math.round(data.study.desired_retention * 100)
  return (
    <section className="set-section">
      <h2>{t('Lernen')}</h2>
      <div className="set-grid">
        <label className="field">
          {t('Neue Karten pro Tag')}
          <input className="text-input" type="number" min={0} max={9999} value={perDay} onChange={(e) => { setPerDay(Math.max(0, Number(e.target.value) || 0)); setSaved(false) }} />
        </label>
        <label className="field">
          {t('Ziel-Erinnerungsquote: {n} %', { n: retention })}
          <input type="range" min={80} max={97} value={retention} onChange={(e) => { setRetention(Number(e.target.value)); setSaved(false) }} />
          <span className="muted small">{t('90 % passt für die meisten.')}</span>
        </label>
      </div>
      <div className="set-row">
        <button className="btn primary" disabled={!dirty} onClick={async () => { onSaved(await save({ study: { new_cards_per_day: perDay, desired_retention: retention / 100 } })); setSaved(true) }}>{t('Speichern')}</button>
        {saved && <span className="set-state saved">{t('Gespeichert')}</span>}
      </div>
    </section>
  )
}

const INSTALL_LABEL: Record<UpdateInfo['install'], string> = {
  installer: 'Windows-Installer',
  portable: 'Windows, portabel (ZIP)',
  app: 'macOS-App',
  deb: 'Linux-Paket (.deb)',
  tarball: 'Linux, portabel (tar.gz)',
  docker: 'Docker',
  source: 'aus dem Quellcode gebaut',
}

function UpdatesSection({ data, onSaved }: { data: SettingsData; onSaved: (d: SettingsData) => void }) {
  const [state, setState] = useState<{ kind: 'idle' | 'checking' | 'current' | 'error'; msg?: string } | { kind: 'found'; release: Release }>({ kind: 'idle' })
  const info = data.update
  const [auto, setAuto] = useState(info.auto_check)
  return (
    <section className="set-section">
      <h2>{t('Updates')}</h2>
      <p className="muted">
        {t('Installiert: Synapse {v} ({how}).', { v: data.version, how: t(INSTALL_LABEL[info.install] ?? info.install) })}
      </p>
      <label className="set-check">
        <input
          type="checkbox"
          checked={auto}
          onChange={async (e) => {
            const on = e.target.checked
            setAuto(on)
            try {
              onSaved(await save({ updates: { auto_check: on } }))
            } catch {
              setAuto(!on)
            }
          }}
        />
        {t('Automatisch nach Updates suchen')}
      </label>
      <Hint short={t('Deine Notizen werden dabei nicht übertragen.')} full={t('Fragt beim Start und alle sechs Stunden bei GitHub nach, ob es eine neue Version gibt. Dabei werden keine Notizen oder Daten übertragen.')} />
      <div className="set-row">
        <button
          className="btn"
          disabled={state.kind === 'checking'}
          onClick={async () => {
            setState({ kind: 'checking' })
            try {
              const release = await checkForUpdate(info, data.version)
              setState(release ? { kind: 'found', release } : { kind: 'current' })
            } catch (e) {
              setState({ kind: 'error', msg: (e as Error).message })
            }
          }}
        >
          {state.kind === 'checking' ? t('Prüfe…') : t('Jetzt prüfen')}
        </button>
        {state.kind === 'current' && <span className="set-state ok">✓ {t('Du hast die neueste Version.')}</span>}
        {state.kind === 'error' && <span className="set-state error">{state.msg}</span>}
      </div>
      {state.kind === 'found' && (
        <div className="update-found">
          <b>{t('Synapse {v} ist verfügbar.', { v: state.release.version })}</b>
          <UpdateActions release={state.release} info={info} />
        </div>
      )}
    </section>
  )
}
