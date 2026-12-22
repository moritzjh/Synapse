import { useEffect } from 'react'
import { Icon } from '../components/Icons'
import { t } from '../i18n'
import { pauseScans, readScans, useOcrProgress } from './runner'

const EVERY = 3 * 60_000

/** Reads new scans while the app is open (`active`), and shows what it is doing in the sidebar. */
export default function OcrProgress({ active }: { active: boolean }) {
  const progress = useOcrProgress()
  useEffect(() => {
    if (!active) return
    const look = () => void readScans()
    const first = setTimeout(look, 15_000)
    const timer = setInterval(look, EVERY)
    return () => {
      clearTimeout(first)
      clearInterval(timer)
    }
  }, [active])
  if (!progress.running) return null
  return (
    <div className="ocr-progress" role="status">
      <span>{t('Scans werden gelesen: {a} von {b}', { a: Math.min(progress.done + 1, progress.total), b: progress.total })}</span>
      <button className="icon-btn" aria-label={t('Anhalten')} title={t('Anhalten. Weiter geht es in den Einstellungen.')} onClick={() => void pauseScans()}><Icon name="x" /></button>
    </div>
  )
}
