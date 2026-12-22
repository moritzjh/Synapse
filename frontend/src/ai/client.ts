/**
 * Optional AI assistant with the user's own key.
 *
 * The key stays on the server (encrypted in the settings file); the browser
 * never sees it. Requests go to /api/ai/chat, the backend adds the key and
 * forwards them to the provider. No provider = no AI buttons at all.
 */
import { useEffect, useState } from 'react'
import { t } from '../i18n'

export type Provider = 'openai' | 'anthropic' | 'gemini' | 'openrouter' | 'mistral' | 'ollama' | 'custom'

export interface AiConfig {
  provider: Provider | ''
  base_url: string
  model: string
  /** a key is saved on the server (it is never sent to the browser) */
  has_key: boolean
  /** last four characters, to recognize which key it is */
  key_hint: string
  /** other providers with a saved key; not for connected devices */
  saved?: { provider: Provider; key_hint: string }[]
}

export interface ProviderInfo {
  label: string
  baseUrl: string
  model: string
  needsKey: boolean
  keyUrl?: string
  billingUrl?: string
}

export const PROVIDERS: Record<Provider, ProviderInfo> = {
  openai: { label: 'OpenAI', baseUrl: 'https://api.openai.com/v1', model: 'gpt-5-mini', needsKey: true, keyUrl: 'https://platform.openai.com/api-keys', billingUrl: 'https://platform.openai.com/settings/organization/billing/overview' },
  anthropic: { label: 'Anthropic (Claude)', baseUrl: 'https://api.anthropic.com', model: 'claude-opus-5-5', needsKey: true, keyUrl: 'https://platform.claude.com/settings/keys', billingUrl: 'https://platform.claude.com/settings/billing' },
  gemini: { label: 'Google Gemini', baseUrl: 'https://generativelanguage.googleapis.com/v1beta/openai', model: 'gemini-2.5-flash', needsKey: true, keyUrl: 'https://aistudio.google.com/apikey' },
  openrouter: { label: 'OpenRouter', baseUrl: 'https://openrouter.ai/api/v1', model: 'openrouter/auto', needsKey: true, keyUrl: 'https://openrouter.ai/keys', billingUrl: 'https://openrouter.ai/settings/credits' },
  mistral: { label: 'Mistral', baseUrl: 'https://api.mistral.ai/v1', model: 'mistral-small-latest', needsKey: true, keyUrl: 'https://console.mistral.ai/api-keys', billingUrl: 'https://console.mistral.ai/billing' },
  ollama: { label: 'Ollama (lokal)', baseUrl: 'http://localhost:11434/v1', model: 'llama3.2', needsKey: false },
  custom: { label: 'OpenAI-kompatibel (eigene URL)', baseUrl: 'http://localhost:1234/v1', model: '', needsKey: false },
}

/** Base URL and model with the provider defaults filled in. */
export function resolved(c: AiConfig) {
  const p = c.provider ? PROVIDERS[c.provider] : null
  return {
    baseUrl: (c.base_url.trim() || p?.baseUrl || '').replace(/\/+$/, ''),
    model: c.model.trim() || p?.model || '',
  }
}

export function isReady(c: AiConfig | null): c is AiConfig {
  if (!c?.provider || !PROVIDERS[c.provider]) return false
  const { baseUrl, model } = resolved(c)
  return !!baseUrl && !!model && (!PROVIDERS[c.provider].needsKey || c.has_key)
}

// ---- shared config (loaded from /api/settings, updated by the settings page) ----

let current: AiConfig | null = null
let loaded = false
const listeners = new Set<(c: AiConfig | null) => void>()

export function setAiConfig(c: AiConfig | null) {
  current = c
  loaded = true
  listeners.forEach((l) => l(c))
}

async function load() {
  try {
    const res = await fetch('/api/settings')
    if (res.ok) setAiConfig((await res.json()).ai)
  } catch {
    /* backend not reachable – AI stays off */
  }
}

/** The configured AI, or null when none is set up (then hide every AI feature). */
export function useAi(): AiConfig | null {
  const [c, setC] = useState(current)
  useEffect(() => {
    listeners.add(setC)
    if (!loaded) {
      loaded = true
      load()
    }
    return () => void listeners.delete(setC)
  }, [])
  return isReady(c) ? c : null
}

// ---- requests ----

export interface ChatMessage {
  role: 'user' | 'assistant'
  content: string
}

export interface ChatRequest {
  system: string
  messages: ChatMessage[]
  maxTokens?: number
}

/** Streams the answer; `onText` gets the full text so far. Resolves with the final text. */
export async function chat(req: ChatRequest, onText: (text: string) => void, signal?: AbortSignal): Promise<string> {
  let res: Response
  try {
    res = await fetch('/api/ai/chat', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      signal,
      body: JSON.stringify({ system: req.system, messages: req.messages, max_tokens: req.maxTokens ?? 4096 }),
    })
  } catch (e) {
    if ((e as Error).name === 'AbortError') throw e
    throw new Error(t('Synapse ist nicht erreichbar.'))
  }
  if (!res.ok) {
    const body = await res.json().catch(() => ({}))
    throw new Error(body.error ?? res.statusText)
  }
  let text = ''
  const reader = res.body!.pipeThrough(new TextDecoderStream()).getReader()
  let buf = ''
  for (;;) {
    const { value, done } = await reader.read()
    if (done) break
    buf += value
    const lines = buf.split('\n')
    buf = lines.pop() ?? ''
    for (const line of lines) {
      if (!line.trim()) continue
      const msg = JSON.parse(line) as { text?: string; error?: string; kind?: string; done?: boolean }
      if (msg.error) throw new Error(explain(msg.error, msg.kind))
      if (msg.text) {
        text += msg.text
        onText(text)
      }
    }
  }
  return text
}

/** Goes on with another provider whose key is saved. */
export async function switchAi(provider: Provider) {
  const res = await fetch('/api/settings', { method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ ai: { provider } }) })
  const body = await res.json().catch(() => ({}))
  if (!res.ok) throw new Error(body.error ?? res.statusText)
  setAiConfig(body.ai)
}

// The kinds come from backend/src/ai.hpp.
const PROBLEMS = {
  credit: t('Das Guthaben bei deinem KI-Anbieter ist aufgebraucht.'),
  limit: t('Gerade zu viele Anfragen. Warte kurz und versuche es noch einmal.'),
  key: t('Dein KI-Schlüssel wird nicht angenommen.'),
  model: t('Dein Anbieter kennt dieses KI-Modell nicht.'),
  busy: t('Dein KI-Anbieter hat gerade eine Störung.'),
  long: t('Das ist zu viel Text für diese KI.'),
  offline: t('Deine KI ist nicht erreichbar.'),
  declined: t('Die KI hat diese Anfrage abgelehnt.'),
}
export type ProblemKind = keyof typeof PROBLEMS

/** Which kind of problem a message of chat() tells about. */
export const kindOf = (message: string) => (Object.keys(PROBLEMS) as ProblemKind[]).find((k) => message.startsWith(PROBLEMS[k]))

function explain(msg: string, kind?: string): string {
  if (/No connection to http:\/\/(localhost|127\.0\.0\.1):11434/.test(msg)) return `${PROBLEMS.offline} ${t('Läuft Ollama?')}`
  return kind && kind in PROBLEMS ? PROBLEMS[kind as ProblemKind] : msg
}
