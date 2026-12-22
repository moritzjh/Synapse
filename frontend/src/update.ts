/**
 * Update check: asks GitHub for the newest release and compares versions.
 *
 * The desktop app can install the update itself (window.synapseInstallUpdate,
 * see backend/desktop/updater.cpp); everywhere else we show how to update.
 */
import { useEffect, useState } from 'react'
import { t } from './i18n'

export interface UpdateInfo {
  install: 'installer' | 'portable' | 'app' | 'deb' | 'tarball' | 'docker' | 'source'
  platform: 'windows' | 'macos' | 'linux'
  arch: 'x64' | 'arm64'
  feed: string
  auto_check: boolean
}

export interface Release {
  version: string
  notes: string
  page: string
  asset: { url: string; digest: string; size: number } | null
}

interface GithubAsset {
  name: string
  browser_download_url: string
  digest?: string | null
  size: number
}

type Desktop = { synapseInstallUpdate?: (url: string, digest: string) => Promise<boolean> }
const desktop = window as unknown as Desktop

/** 0.10.0 > 0.9.2; a leading "v" is ignored. */
export function isNewer(candidate: string, current: string): boolean {
  const parse = (v: string) => v.replace(/^v/, '').split(/[.-]/).map((x) => parseInt(x, 10) || 0)
  const a = parse(candidate)
  const b = parse(current)
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    if ((a[i] ?? 0) !== (b[i] ?? 0)) return (a[i] ?? 0) > (b[i] ?? 0)
  }
  return false
}

function assetPattern(info: UpdateInfo): RegExp | null {
  switch (info.install) {
    case 'installer':
      return new RegExp(`^Synapse-Setup-[\\d.]+-windows-${info.arch}\\.exe$`)
    case 'app':
      return new RegExp(`-macos-${info.arch}\\.dmg$`)
    case 'deb':
      return new RegExp(`_${info.arch === 'x64' ? 'amd64' : 'arm64'}\\.deb$`)
    default:
      return null
  }
}

/** The newest release if it is newer than `current`, else null. */
export async function checkForUpdate(info: UpdateInfo, current: string): Promise<Release | null> {
  const res = await fetch(info.feed, { headers: { Accept: 'application/vnd.github+json' } })
  if (!res.ok) throw new Error(t('Update-Prüfung fehlgeschlagen ({status}).', { status: res.status }))
  const r = await res.json()
  const version = String(r.tag_name ?? '').replace(/^v/, '')
  if (!version || r.draft || r.prerelease || !isNewer(version, current)) return null
  const pattern = assetPattern(info)
  const a = pattern ? (r.assets as GithubAsset[] | undefined)?.find((x) => pattern.test(x.name)) : undefined
  return {
    version,
    notes: String(r.body ?? ''),
    page: String(r.html_url ?? 'https://github.com/moritzjh/Synapse/releases/latest'),
    asset: a ? { url: a.browser_download_url, digest: a.digest ?? '', size: a.size } : null,
  }
}

/** True if this copy can replace itself (desktop app, installed version). */
export function canInstall(r: Release): boolean {
  return !!desktop.synapseInstallUpdate && !!r.asset?.digest
}

const ERRORS: Record<string, string> = {
  url: 'Die Download-Adresse wurde abgelehnt.',
  checksum: 'Die heruntergeladene Datei ist beschädigt (Prüfsumme stimmt nicht).',
  unsigned: 'Dieses Update hat noch keine Unterschrift und wurde deshalb nicht installiert. Bitte versuche es später noch einmal.',
  signature: 'Die Unterschrift des Updates stimmt nicht. Es wurde nicht installiert und könnte gefälscht sein.',
  old: 'Dieses Update ist nicht neuer als deine Version.',
  download: 'Der Download ist fehlgeschlagen. Bist du online?',
  'not-writable': 'Synapse darf seinen eigenen Ordner nicht ändern. Bitte das Update manuell installieren.',
  cancelled: 'Abgebrochen.',
  unsupported: 'Diese Installation kann sich nicht selbst aktualisieren.',
  install: 'Die Installation ist fehlgeschlagen.',
  busy: 'Ein Update läuft bereits.',
}

/** Downloads, checks and installs; the app then closes and restarts in the new version. */
export async function installUpdate(r: Release): Promise<void> {
  try {
    await desktop.synapseInstallUpdate!(r.asset!.url, r.asset!.digest)
  } catch (e) {
    const raw = typeof e === 'string' ? e : (e as Error).message ?? String(e)
    const [code, ...rest] = raw.split(': ')
    const msg = ERRORS[code] ? t(ERRORS[code]) : raw
    throw new Error(rest.length && code !== 'cancelled' ? `${msg} (${rest.join(': ')})` : msg)
  }
}

/** How to update when the app cannot do it itself. */
export function manualHint(info: UpdateInfo): string {
  switch (info.install) {
    case 'docker':
      return 'docker compose pull && docker compose up -d'
    case 'source':
      return 'git pull'
    default:
      return ''
  }
}

// ---- background check (on start and every 6 hours) ----

const DISMISSED = 'synapse.update.dismissed'

export function dismissedVersion(): string {
  try {
    return localStorage.getItem(DISMISSED) ?? ''
  } catch {
    return ''
  }
}

export function dismiss(version: string) {
  try {
    localStorage.setItem(DISMISSED, version)
  } catch {
    /* private mode */
  }
}

export interface UpdateState {
  release: Release
  info: UpdateInfo
}

export function useUpdateCheck(): UpdateState | null {
  const [state, setState] = useState<UpdateState | null>(null)
  useEffect(() => {
    let stop = false
    const run = async () => {
      try {
        const s = await (await fetch('/api/settings')).json()
        const info = s.update as UpdateInfo | undefined
        // a connected phone cannot update the computer
        if (!info?.auto_check || s.remote || stop) return
        const release = await checkForUpdate(info, s.version)
        if (!stop) setState(release && release.version !== dismissedVersion() ? { release, info } : null)
      } catch {
        /* offline or rate limited – try again later */
      }
    }
    run()
    const timer = setInterval(run, 6 * 60 * 60 * 1000)
    return () => {
      stop = true
      clearInterval(timer)
    }
  }, [])
  return state
}
