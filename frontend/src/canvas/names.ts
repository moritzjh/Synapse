import { titleOf, type NoteSummary } from '../api'
import { baseOf } from '../components/tree'
import { t } from '../i18n'
import type { CardNode } from './model'

export const isImage = (file: string) => /\.(png|jpe?g|gif|webp|avif|bmp|svg)$/i.test(file)
export const isPdf = (file: string) => /\.pdf$/i.test(file)
export const isCanvas = (file: string) => /\.canvas$/i.test(file)

export const canvasTitle = (path: string) => baseOf(path).replace(/\.canvas$/, '')

/** What a card is called in lists and for screen readers. */
export function cardName(card: CardNode, note?: NoteSummary): string {
  if (card.type === 'text') return (card.text ?? '').trim().slice(0, 80) || t('Leere Textkarte')
  if (card.type === 'group') return String(card.label ?? '') || t('Gruppe')
  if (card.type === 'link') return String(card.url ?? '')
  return note ? titleOf(note.title) : baseOf(String(card.file ?? '')) || t('Unbekannte Karte')
}
