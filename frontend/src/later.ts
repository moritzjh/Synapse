import { lazy, type ComponentType, type LazyExoticComponent } from 'react'

/**
 * Pages that are loaded after the first one. It shows quickly, and the others are fetched as soon
 * as the browser has nothing to do, so opening them does not take any longer than before.
 */
const waiting: (() => Promise<unknown>)[] = []

// eslint-disable-next-line @typescript-eslint/no-explicit-any -- like React.lazy: the props are those of the page
export function later<T extends ComponentType<any>>(load: () => Promise<{ default: T }>): LazyExoticComponent<T> {
  waiting.push(load)
  return lazy(() => load().catch((e) => reload(e)))
}

/** Synapse was updated while this window was open: the old files are gone, the page has to start anew. Only once, in case it is something else. */
function reload(e: unknown): Promise<never> {
  const KEY = 'synapse.reloaded'
  try {
    if (navigator.onLine && Date.now() - Number(sessionStorage.getItem(KEY) ?? 0) > 60_000) {
      sessionStorage.setItem(KEY, String(Date.now()))
      // what was just written is still being saved
      setTimeout(() => location.reload(), 1500)
      return new Promise(() => {})
    }
  } catch {
    /* private mode */
  }
  throw e
}

/** Fetches the other pages one after the other. Returns how to stop. */
export function preload(): () => void {
  let stopped = false
  const idle = (run: () => void) => (window.requestIdleCallback ? window.requestIdleCallback(run, { timeout: 4000 }) : setTimeout(run, 300))
  const next = () => {
    const load = !stopped && waiting.shift()
    if (load) idle(() => void load().catch(() => {}).then(next))
  }
  const timer = setTimeout(next, 1200)
  return () => {
    stopped = true
    clearTimeout(timer)
  }
}
