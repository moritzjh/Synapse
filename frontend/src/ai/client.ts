/**
 * Optional AI assistant with the user's own key.
 *
 * Calls go straight from the browser to the provider – Synapse never sends
 * notes anywhere unless a provider is configured in the settings, and only
 * when the user starts an AI action. No provider = no AI buttons at all.
 *
 *   OpenAI-compatible (OpenAI, Gemini, OpenRouter, Mistral, Groq, Ollama, LM Studio, …): /chat/completions with SSE
 *   Anthropic: official SDK, streamed
 */
import { useEffect, useState } from 'react'
import { t } from '../i18n'

export type Provider = 'openai' | 'anthropic' | 'gemini' | 'openrouter' | 'mistral' | 'ollama' | 'custom'

export interface AiConfig {
  provider: Provider | ''
  base_url: string
  model: string
  key: string
}

export interface ProviderInfo {
  label: string
  baseUrl: string
  model: string
  needsKey: boolean
  keyUrl?: string
}

export const PROVIDERS: Record<Provider, ProviderInfo> = {
  openai: { label: 'OpenAI', baseUrl: 'https://api.openai.com/v1', model: 'gpt-5-mini', needsKey: true, keyUrl: 'https://platform.openai.com/api-keys' },
  anthropic: { label: 'Anthropic (Claude)', baseUrl: 'https://api.anthropic.com', model: 'claude-opus-5-5', needsKey: true, keyUrl: 'https://platform.claude.com/settings/keys' },
  gemini: { label: 'Google Gemini', baseUrl: 'https://generativelanguage.googleapis.com/v1beta/openai', model: 'gemini-2.5-flash', needsKey: true, keyUrl: 'https://aistudio.google.com/apikey' },
  openrouter: { label: 'OpenRouter', baseUrl: 'https://openrouter.ai/api/v1', model: 'openrouter/auto', needsKey: true, keyUrl: 'https://openrouter.ai/keys' },
  mistral: { label: 'Mistral', baseUrl: 'https://api.mistral.ai/v1', model: 'mistral-small-latest', needsKey: true, keyUrl: 'https://console.mistral.ai/api-keys' },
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
  return !!baseUrl && !!model && (!PROVIDERS[c.provider].needsKey || !!c.key.trim())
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
export async function chat(c: AiConfig, req: ChatRequest, onText: (text: string) => void, signal?: AbortSignal): Promise<string> {
  try {
    return c.provider === 'anthropic' ? await anthropicChat(c, req, onText, signal) : await openaiChat(c, req, onText, signal)
  } catch (e) {
    if ((e as Error).name === 'AbortError' || signal?.aborted) throw e
    throw new Error(explain(c, e as Error))
  }
}

function explain(c: AiConfig, e: Error): string {
  const msg = e.message || String(e)
  if (e instanceof TypeError || /Failed to fetch|NetworkError|Load failed/i.test(msg)) {
    if (c.provider === 'ollama')
      return t('Ollama ist nicht erreichbar. Läuft es? Bei Zugriff über eine andere Adresse als localhost: OLLAMA_ORIGINS="*" setzen.')
    return t('Keine Verbindung zu {url} (Netzwerk oder CORS).', { url: resolved(c).baseUrl })
  }
  return msg
}

async function openaiChat(c: AiConfig, req: ChatRequest, onText: (t: string) => void, signal?: AbortSignal) {
  const { baseUrl, model } = resolved(c)
  const headers: Record<string, string> = { 'Content-Type': 'application/json' }
  if (c.key.trim()) headers.Authorization = `Bearer ${c.key.trim()}`
  if (c.provider === 'openrouter') headers['X-Title'] = 'Synapse'
  const res = await fetch(`${baseUrl}/chat/completions`, {
    method: 'POST',
    headers,
    signal,
    body: JSON.stringify({
      model,
      stream: true,
      max_completion_tokens: req.maxTokens ?? 4096,
      messages: [{ role: 'system', content: req.system }, ...req.messages],
    }),
  })
  if (!res.ok) {
    const body = await res.text()
    let detail = body
    try {
      detail = JSON.parse(body).error?.message ?? body
    } catch {
      /* plain text */
    }
    throw new Error(`${res.status}: ${detail.slice(0, 300)}`)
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
      const data = line.replace(/^data:\s?/, '').trim()
      if (!line.startsWith('data:') || !data || data === '[DONE]') continue
      try {
        const delta = JSON.parse(data).choices?.[0]?.delta?.content
        if (delta) {
          text += delta
          onText(text)
        }
      } catch {
        /* keep-alive or partial line */
      }
    }
  }
  return text
}

// Models that accept the server-side refusal fallback ("default" picks the fallback model).
const FALLBACK_MODELS = new Set(['claude-fable-5-2', 'claude-fable-5-1', 'claude-opus-5-5', 'claude-opus-5', 'claude-sonnet-5-5'])

async function anthropicChat(c: AiConfig, req: ChatRequest, onText: (t: string) => void, signal?: AbortSignal) {
  const { default: Anthropic } = await import('@anthropic-ai/sdk') // only loaded when Claude is used
  const { baseUrl, model } = resolved(c)
  // The key is the user's own and stays on their machine; the request goes straight to Anthropic.
  const client = new Anthropic({ apiKey: c.key.trim(), baseURL: baseUrl, dangerouslyAllowBrowser: true })
  const stream = client.beta.messages.stream(
    {
      model,
      max_tokens: req.maxTokens ?? 16000,
      system: req.system,
      messages: req.messages,
      ...(FALLBACK_MODELS.has(model) ? { betas: ['server-side-fallback-2026-07-01'], fallbacks: 'default' as const } : {}),
    },
    { signal },
  )
  let text = ''
  stream.on('text', (delta) => {
    text += delta
    onText(text)
  })
  const final = await stream.finalMessage()
  if (final.stop_reason === 'refusal') throw new Error(t('Die KI hat diese Anfrage abgelehnt.'))
  return text
}
