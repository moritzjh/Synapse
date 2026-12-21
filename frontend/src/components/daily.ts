/** Day in local time as "2026-12-21", the title of its daily note (same as in Obsidian). */
export const isoDay = (d = new Date()) =>
  `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`

export const isDay = (title: string) => /^\d{4}-\d{2}-\d{2}$/.test(title) && !Number.isNaN(Date.parse(title))

/** Local time as "14:05". */
export const clock = (d = new Date()) => `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`
