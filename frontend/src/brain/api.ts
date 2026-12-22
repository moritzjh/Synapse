import { useSyncExternalStore } from 'react'
import { lang, t } from '../i18n'

export type Category = 'projects' | 'areas' | 'resources' | 'archive'
export type Home = 'inbox' | Category
export const CATEGORIES: Category[] = ['projects', 'areas', 'resources', 'archive']

/** A folder with a category, see backend/src/brain.hpp. */
export interface Item {
  path: string
  name: string
  notes: number
  updated_at: number
  /** projects and archive */
  goal?: string
  due?: string
  /** archive: where it was and when it was put away */
  from?: string
  at?: number
}

export interface InboxNote {
  id: number
  title: string
  path: string
  created_at: number
  updated_at: number
}

export type Brain = { on: false; wiki: boolean } | BrainOn
export interface BrainOn extends Record<Category, Item[]> {
  on: true
  wiki: boolean
  homes: Record<Home, string>
  /** folders that were given a category by hand */
  folders: Record<string, Category>
  inbox: InboxNote[]
  /** notes directly in a home folder */
  loose: Record<Category, number>
}

export interface Suggestion {
  path: string
  category: Category
  /** title of the similar note there */
  because: string
}

async function request<T>(method: string, path: string, body?: unknown): Promise<T> {
  let res: Response
  try {
    res = await fetch(`/api/brain${path}`, {
      method,
      headers: body === undefined ? undefined : { 'Content-Type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
    })
  } catch {
    throw new Error(t('Synapse ist nicht erreichbar.'))
  }
  if (!res.ok) throw new Error(explain((await res.json().catch(() => ({}))).error ?? res.statusText))
  return res.json()
}

/** The messages people can run into by normal use. */
function explain(msg: string): string {
  if (/a folder with this name already/.test(msg)) return t('Einen Ordner mit diesem Namen gibt es schon.')
  if (/name without a slash/.test(msg)) return t('Bitte gib einen Namen ohne Schrägstrich ein.')
  if (/each of the five needs its own folder/.test(msg)) return t('Eingang, Projekte, Bereiche, Ressourcen und Archiv brauchen je einen eigenen Ordner.')
  if (/inbox cannot contain/.test(msg)) return t('Die anderen Ordner dürfen nicht im Eingang liegen.')
  if (/archive is inside/.test(msg)) return t('Das Archiv liegt in diesem Ordner.')
  return msg
}

export const brainApi = {
  setOptions: (o: { on?: boolean; wiki?: boolean; homes?: Partial<Record<Home, string>>; folders?: Record<string, Category> }) =>
    request<Brain>('PUT', '', { ...o, lang }).then(publish),
  capture: (text: string, title?: string) => request<{ id: number; title: string }>('POST', '/capture', { text, title, lang }),
  suggest: (id: number) => request<Suggestion[]>('GET', `/suggest/${id}`),
  createProject: (p: { name: string; goal: string; due: string }) => request<{ path: string }>('POST', '/projects', p),
  updateProject: (p: { path: string; goal: string; due: string }) => request<{ path: string }>('PUT', '/projects', p),
  archive: (path: string) => request<{ path: string }>('POST', '/archive', { path }),
  reopen: (path: string) => request<{ path: string }>('POST', '/reopen', { path }),
}

// ---- shared state: both modes are off until the server says otherwise ----

let current: Brain = { on: false, wiki: false }
let known = JSON.stringify(current)
const listeners = new Set<() => void>()

function publish(next: Brain): Brain {
  const text = JSON.stringify(next)
  if (text === known) return current // nothing to draw again
  known = text
  current = next
  listeners.forEach((l) => l())
  return next
}

export const refreshBrain = () => request<Brain>('GET', '').then(publish).catch(() => current)

export const useBrain = (): Brain =>
  useSyncExternalStore(
    (l) => {
      listeners.add(l)
      return () => listeners.delete(l)
    },
    () => current,
  )

// ---- words ----

export const CATEGORY_NAME: Record<Category, string> = { projects: t('Projekte'), areas: t('Bereiche'), resources: t('Ressourcen'), archive: t('Archiv') }
export const CATEGORY_ONE: Record<Category, string> = { projects: t('Projekt'), areas: t('Bereich'), resources: t('Ressource'), archive: t('Archiv') }
export const CATEGORY_HELP: Record<Category, string> = {
  projects: t('Was ein Ziel hat und irgendwann fertig ist, zum Beispiel ein Referat.'),
  areas: t('Worum du dich dauerhaft kümmerst, zum Beispiel ein Schulfach oder deine Gesundheit.'),
  resources: t('Themen, die dich interessieren und die du später brauchen könntest.'),
  archive: t('Was abgeschlossen ist. Es bleibt auffindbar, steht aber nicht mehr im Weg.'),
}

export const countNotes = (n: number) => (n === 1 ? t('1 Notiz') : t('{n} Notizen', { n }))

/** Whole days from today to "2026-12-21", negative when it is over. */
export function daysUntil(day: string): number {
  const [y, m, d] = day.split('-').map(Number)
  const now = new Date()
  return Math.round((Date.UTC(y, m - 1, d) - Date.UTC(now.getFullYear(), now.getMonth(), now.getDate())) / 86_400_000)
}

export function dueLabel(day: string): string {
  const n = daysUntil(day)
  if (n === 0) return t('heute fällig')
  if (n === 1) return t('morgen fällig')
  if (n > 1) return t('noch {n} Tage', { n })
  return n === -1 ? t('seit gestern überfällig') : t('seit {n} Tagen überfällig', { n: -n })
}
