import { t } from '../i18n'

/** Day in local time as "2026-12-21", the title of its daily note (same as in Obsidian). */
export const isoDay = (d = new Date()) =>
  `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`

export const isDay = (title: string) => /^\d{4}-\d{2}-\d{2}$/.test(title) && !Number.isNaN(Date.parse(title))

/** Local time as "14:05". */
export const clock = (d = new Date()) => `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`

/** Calendar days until then: in the morning of the exam it is "today", however many hours are left. */
export function daysUntil(ms: number) {
  const midnight = (d: Date) => new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime()
  return Math.round((midnight(new Date(ms)) - midnight(new Date())) / 86_400_000)
}
export const inDays = (n: number) => (n < 0 ? t('vorbei') : n === 0 ? t('heute') : n === 1 ? t('morgen') : t('in {n} Tagen', { n }))
