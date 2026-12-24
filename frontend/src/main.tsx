import './early'
import { StrictMode } from 'react'
import { createRoot } from 'react-dom/client'
import 'katex/dist/katex.min.css'
import './index.css'
import './touch.css'
import './keyboard'
import './dialogs'
import Gate from './components/Gate'

// Desktop app: links to websites open in the normal browser, not inside the app window.
const desktop = window as unknown as { __SYNAPSE_DESKTOP__?: boolean; synapseOpenExternal?: (url: string) => Promise<void> }
if (desktop.__SYNAPSE_DESKTOP__) {
  document.addEventListener(
    'click',
    (e) => {
      const a = (e.target as HTMLElement).closest?.('a[href]') as HTMLAnchorElement | null
      if (!a || !/^(https?:|mailto:)/.test(a.href) || a.origin === location.origin) return
      e.preventDefault()
      desktop.synapseOpenExternal?.(a.href)
    },
    true,
  )
}

createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <Gate />
  </StrictMode>,
)
