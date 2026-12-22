import { useEffect, useState } from 'react'
import { accessRequest, getSession } from '../auth'

export interface Peer {
  id: string
  name: string
  /** Empty: the other device connects to this one. */
  url: string
  auto: boolean
  state: 'idle' | 'ask' | 'ask_delete' | 'syncing' | 'offline' | 'error'
  error: string
  ask: { here?: number; there?: number; other_vault?: boolean; where?: 'here' | 'there'; count?: number; of?: number } | null
  done: number
  total: number
  last_at: number
  linked: boolean
  waiting: number
  problems: { title: string; note: number | null; why: string }[]
}

export interface Pairing {
  state: 'listening' | 'compare' | 'waiting' | 'done' | 'failed'
  error: string
  name: string
  number: string
  peer: string
  started_here: boolean
  seconds: number
}

export interface SyncStatus {
  name: string
  notes: number
  peers: Peer[]
  pairing: Pairing | null
  conflicts: number
}

export interface Conflict {
  id: number
  title: string
  path: string
  /** A second version beside the note itself, not a box inside it. */
  second: boolean
  /** The path, if it is a canvas and not a note. */
  canvas?: string
}

export const syncApi = {
  status: () => accessRequest<SyncStatus>('/peers'),
  rename: (name: string) => accessRequest<SyncStatus>('/peers', 'PUT', { name }),
  listen: (on: boolean) => accessRequest<SyncStatus>('/peers/listen', 'POST', { on }),
  connect: (address: string) => accessRequest<SyncStatus>('/peers/connect', 'POST', { address }),
  confirm: (same: boolean) => accessRequest<SyncStatus>('/peers/confirm', 'POST', { same }),
  begin: (id: string) => accessRequest(`/peers/${id}/begin`, 'POST', {}),
  now: (id: string) => accessRequest(`/peers/${id}/sync`, 'POST', {}),
  deletions: (id: string, carry_out: boolean) => accessRequest(`/peers/${id}/deletions`, 'POST', { carry_out }),
  change: (id: string, patch: { auto?: boolean; url?: string }) => accessRequest(`/peers/${id}`, 'PUT', patch),
  remove: (id: string) => accessRequest(`/peers/${id}`, 'DELETE'),
  conflicts: () => accessRequest<Conflict[]>('/peers/conflicts'),
  resolved: (c: Conflict) =>
    c.canvas ? accessRequest('/peers/conflicts/canvas/resolved', 'POST', { path: c.canvas }) : accessRequest(`/peers/conflicts/${c.id}/resolved`, 'POST', {}),
}

/** Whether device sync needs somebody: a question, an error with a way out, or notes changed on two devices. */
export function useSyncAttention() {
  const [on, setOn] = useState(false)
  useEffect(() => {
    let timer: ReturnType<typeof setTimeout>
    let stopped = false
    const look = async () => {
      if (!document.hidden) {
        const s = await syncApi.status().catch(() => null)
        if (stopped) return
        if (s) setOn(s.conflicts > 0 || s.peers.some((p) => p.state === 'ask' || p.state === 'ask_delete' || p.state === 'error'))
      }
      timer = setTimeout(look, 20_000)
    }
    getSession().then((s) => { if (s.manage && !stopped) void look() }).catch(() => {})
    return () => {
      stopped = true
      clearTimeout(timer)
    }
  }, [])
  return on
}
