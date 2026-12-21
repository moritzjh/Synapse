import { request, titleOf, type NoteSummary, type Tree } from '../api'
import type { Doc } from '../editor/doc'
import { lang, t } from '../i18n'
import { clock, isoDay } from './daily'

/** Content of a template with date, time and title filled in. */
export const renderTemplate = (id: number, title: string) =>
  request<{ doc: Doc }>(`/templates/${id}/render`, { method: 'POST', body: JSON.stringify({ title, now: `${isoDay()}T${clock()}`, lang }) }).then((r) => r.doc)

const inside = (path: string, folder: string) => path.startsWith(folder + '/')

/** Is this path in a templates folder? Placeholders are kept there and its cards are not studied. */
export const isTemplatePath = (tree: Tree, path: string) => (tree.template_folders ?? []).some((f) => inside(path, f))

export const templatesOf = (tree: Tree): NoteSummary[] =>
  tree.notes.filter((n) => isTemplatePath(tree, n.path)).sort((a, b) => titleOf(a.title).localeCompare(titleOf(b.title)))

const STARTERS: Record<'de' | 'en', { title: string; markdown: string }[]> = {
  de: [
    { title: 'Tagesnotiz', markdown: '## Heute gelernt\n\n\n\n## Noch unklar\n\n\n\n## Für morgen\n\n- [ ] Karten wiederholen\n' },
    { title: 'Vorlesung', markdown: '**Datum:** {{date:DD.MM.YYYY}}\n\n## Worum geht es?\n\n\n\n## Wichtige Begriffe\n\n\n\n## Fragen an mich selbst\n\n\n\n## Zusammenfassung in eigenen Worten\n' },
    { title: 'Buch oder Text', markdown: '**Autor:** \n\n**Gelesen am:** {{date:DD.MM.YYYY}}\n\n## Kernaussage\n\n\n\n## Belege und Beispiele\n\n\n\n## Was ich davon halte\n' },
  ],
  en: [
    { title: 'Daily note', markdown: '## Learned today\n\n\n\n## Still unclear\n\n\n\n## For tomorrow\n\n- [ ] Review cards\n' },
    { title: 'Lecture', markdown: '**Date:** {{date:MMMM D, YYYY}}\n\n## What is it about?\n\n\n\n## Key terms\n\n\n\n## Questions for myself\n\n\n\n## Summary in my own words\n' },
    { title: 'Book or article', markdown: '**Author:** \n\n**Read on:** {{date:MMMM D, YYYY}}\n\n## Main point\n\n\n\n## Evidence and examples\n\n\n\n## What I think of it\n' },
  ],
}

/** Puts a few templates into the templates folder; one with the same name is left alone. Returns how many were added. */
export async function addStarters(tree: Tree): Promise<number> {
  const known = tree.template_folders ?? []
  const folder = known.length === 1 ? known[0] : (known.find((f) => tree.folders.includes(f)) ?? t('Vorlagen'))
  const taken = new Set(templatesOf(tree).map((n) => n.title.toLowerCase()))
  const missing = STARTERS[lang].filter((s) => !taken.has(s.title.toLowerCase()))
  for (const s of missing) await request('/notes', { method: 'POST', body: JSON.stringify({ ...s, folder }) })
  return missing.length
}
