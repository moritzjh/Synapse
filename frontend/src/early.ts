/**
 * The list of notes is asked for before anything else is prepared, as nothing can be shown without it: one wait for the
 * server less on a slow connection. Imported first by main.tsx. Somebody who is not signed in only gets a refusal.
 */
let first: Promise<Response | null> | null = fetch('/api/tree', { cache: 'no-store' }).then((r) => (r.ok ? r : null), () => null)
const asked = Date.now()

/** That answer, once, while it is new. null = ask again. `signal` ends the waiting. */
export function earlyTree(signal?: AbortSignal | null): Promise<Response | null> {
  const answer = Date.now() - asked < 5000 ? first : null
  first = null
  if (!answer || !signal) return answer ?? Promise.resolve(null)
  return Promise.race([answer, new Promise<never>((_, no) => signal.addEventListener('abort', () => no(new DOMException('', 'AbortError'))))])
}
