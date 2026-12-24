import { useBack } from '../back'
import { useCallback, useEffect, useRef, useState } from 'react'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { keepThought, ready } from '../offline/pack'
import { useOffline } from '../offline/state'
import { brainApi, refreshBrain, useBrain } from './api'

const isMac = /Mac|iPhone|iPad/.test(navigator.platform)
export const CAPTURE_KEY = isMac ? '⌃⌥N' : 'Alt+N'

let openIt: (() => void) | null = null
/** Opens the small window for a thought, from anywhere in the app. */
export const openCapture = () => openIt?.()

const MAX = 100_000
let draft = '' // closed by accident: the thought is still there

/** What another app shared with the installed app (see public/manifest-share.webmanifest), once. */
function takeShared(): string {
  const p = new URLSearchParams(location.search)
  const parts = ['share_title', 'share_text', 'share_url'].map((k) => (p.get(k) ?? '').trim().slice(0, MAX))
  if (!parts.some(Boolean)) return ''
  history.replaceState(null, '', location.pathname)
  // many apps send the address twice, or the title inside the text
  return parts.filter((s, i) => s && !parts.some((o, j) => j !== i && (o.includes(s) && (o !== s || j < i)))).join('\n')
}

/** The capture window, its shortcut, and a short note afterwards that it is safe. */
export default function Capture({ onOpenNote, onSaved }: { onOpenNote: (id: number) => void; onSaved: () => void }) {
  const { on: brain } = useBrain()
  const { offline } = useOffline()
  const on = brain || offline
  const [open, setOpen] = useState(false)
  const [text, setText] = useState('')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)
  const [saved, setSaved] = useState<{ id?: number; title: string; waits?: boolean } | null>(null)
  const before = useRef<HTMLElement | null>(null)
  const box = useRef<HTMLDivElement>(null)
  const isOpen = useRef(false)
  isOpen.current = open

  const show = useCallback((prefill?: string) => {
    before.current = document.activeElement as HTMLElement | null
    setText(prefill || draft)
    setError(null)
    setSaved(null)
    setOpen(true)
  }, [])
  const close = useCallback((keep: string) => {
    draft = keep
    setOpen(false)
    before.current?.focus?.()
  }, [])
  useBack(() => close(text), open)

  useEffect(() => {
    if (!on) return
    openIt = () => show()
    const onKey = (e: KeyboardEvent) => {
      // e.code: with Alt, e.key is a special character on a Mac
      if (e.code !== 'KeyN' || !e.altKey || e.shiftKey || e.metaKey || e.ctrlKey !== isMac) return
      e.preventDefault()
      e.stopPropagation()
      if (!e.repeat && !isOpen.current) show() // open already: what is written there stays
    }
    window.addEventListener('keydown', onKey, true) // before the editor
    // Shared from another app: shown first, never saved by itself. Any web page could open such an address.
    const shared = takeShared()
    if (shared) show(shared)
    return () => {
      openIt = null
      window.removeEventListener('keydown', onKey, true)
    }
  }, [on, show])

  // Only with the mode on does the installed app offer itself in the "share" menu of the phone.
  useEffect(() => {
    if (!brain) return
    const link = document.querySelector<HTMLLinkElement>('link[rel="manifest"]')
    const normal = link?.getAttribute('href')
    link?.setAttribute('href', '/manifest-share.webmanifest')
    return () => void (normal && link?.setAttribute('href', normal))
  }, [brain])

  useEffect(() => {
    if (!saved) return
    const timer = setTimeout(() => setSaved(null), 6000)
    return () => clearTimeout(timer)
  }, [saved])

  if (!on) return null

  const save = async () => {
    if (!text.trim() || busy) return
    setBusy(true)
    setError(null)
    try {
      // on a device with copies it is written down here first, so it cannot get lost on the way
      const note = ready() ? ((await keepThought(text)) ?? { title: '', waits: true }) : await brainApi.capture(text)
      close('')
      setSaved(note)
      onSaved()
      void refreshBrain()
    } catch (e) {
      setError((e as Error).message)
    } finally {
      setBusy(false)
    }
  }

  return (
    <>
      {open && (
        <div className="modal-backdrop" onMouseDown={(e) => e.target === e.currentTarget && close(text)}>
          <div
            className="modal brain-capture" role="dialog" aria-modal="true" aria-label={t('Gedanke festhalten')} ref={box}
            onKeyDown={(e) => {
              if (e.key === 'Escape') {
                e.stopPropagation()
                close(text)
              }
              if (e.key !== 'Tab') return
              const all = [...box.current!.querySelectorAll<HTMLElement>('button:not(:disabled), textarea')]
              const edge = e.shiftKey ? all[0] : all[all.length - 1]
              if (document.activeElement !== edge) return
              e.preventDefault()
              ;(e.shiftKey ? all[all.length - 1] : all[0]).focus()
            }}
          >
            <header>
              <h2>{t('Gedanke festhalten')}</h2>
              <button className="icon-btn" title={t('Schließen')} aria-label={t('Schließen')} onClick={() => close(text)}><Icon name="x" /></button>
            </header>
            <textarea
              autoFocus
              className="text-input"
              value={text}
              readOnly={busy}
              maxLength={MAX}
              placeholder={t('Gedanke, Zitat oder Link')}
              aria-label={t('Gedanke, Zitat oder Link')}
              onFocus={(e) => e.target.setSelectionRange(e.target.value.length, e.target.value.length)}
              onChange={(e) => setText(e.target.value)}
              onKeyDown={(e) => {
                if (e.key === 'Enter' && (e.ctrlKey || e.metaKey) && !e.nativeEvent.isComposing) {
                  e.preventDefault()
                  void save()
                }
              }}
            />
            {error && <p className="error-text" role="alert">{error}</p>}
            <footer>
              <span className="brain-hint">{brain && !offline ? t('Landet im Eingang.') : t('Wird eine neue Notiz, sobald Synapse erreichbar ist.')}</span>
              <button className="btn primary" disabled={!text.trim() || busy} onClick={save}>
                {t('Behalten')} <kbd>{isMac ? '⌘↵' : t('Strg+↵')}</kbd>
              </button>
            </footer>
          </div>
        </div>
      )}
      {saved && (
        <div className="brain-toast" role="status">
          <span>{saved.waits ? t('Festgehalten, wird später gesendet.') : t('„{title}“ liegt im Eingang.', { title: saved.title })}</span>
          {saved.id && <button className="btn small" onClick={() => { setSaved(null); onOpenNote(saved.id!) }}>{t('Öffnen')}</button>}
        </div>
      )}
    </>
  )
}
