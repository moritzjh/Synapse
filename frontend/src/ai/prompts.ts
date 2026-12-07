import { lang } from '../i18n'

const LANGUAGE = () =>
  lang === 'de'
    ? 'Answer in the language of the note (German if unsure).'
    : 'Answer in the language of the note (English if unsure).'

export const BASE_SYSTEM = () =>
  [
    'You are the study assistant inside Synapse, a notes and flashcard app used by students.',
    'Be accurate and concise. If the notes do not contain something, say so instead of inventing it.',
    'Format answers as Markdown (headings, lists, **bold**, `code`, $LaTeX$ for formulas).',
    LANGUAGE(),
  ].join('\n')

export const CARD_RULES = `Flashcard syntax of Synapse (one card per line, nothing else on the line):
  Question >> Answer        – basic card
  Term :: Definition        – card that is asked in both directions
  Text with {{hidden part}} – cloze card
Write each card as a bullet "- ". Keep answers short (one fact per card), use the note's wording, no numbering, no extra commentary.`

export type Action = 'summarize' | 'simplify' | 'cards' | 'quiz' | 'ask'

export interface ActionInfo {
  label: string
  hint: string
  /** The answer is meant to be inserted into the note. */
  insertable: boolean
}

export function task(action: Action, question: string, onSelection: boolean): string {
  const what = onSelection ? 'the selected passage' : 'the note'
  switch (action) {
    case 'summarize':
      return `Summarize ${what} in a few bullet points: the key ideas a student must remember. Start directly with the list.`
    case 'simplify':
      return `Explain ${what} simply, as if to a first-semester student: plain words, one concrete example, then a one-sentence takeaway.`
    case 'cards':
      return `Create flashcards for ${what}. Cover every important fact, definition and relation, but skip trivia (usually 5–15 cards).\n\n${CARD_RULES}`
    case 'quiz':
      return `Write 5 exam-style questions about ${what} that test understanding, not just recall. Number them; put short model answers in a separate "Answers" section at the end.`
    case 'ask':
      return question
  }
}

/** The note (or selection) as context for one request. */
export function context(title: string, markdown: string, selection: string): string {
  const note = `<note title="${title.replace(/"/g, "'")}">\n${markdown}\n</note>`
  return selection ? `${note}\n\n<selection>\n${selection}\n</selection>` : note
}

export function vaultContext(notes: { title: string; markdown: string }[]): string {
  return notes.map((n) => `<note title="${n.title.replace(/"/g, "'")}">\n${n.markdown}\n</note>`).join('\n\n')
}

export const VAULT_RULES =
  'Answer from the notes below. Mention which note an answer comes from as a wikilink like [[Note title]]. If the notes do not answer the question, say so and then answer briefly from general knowledge, clearly marked as such.'

export const EXPLAIN_FEEDBACK = `The student covered the note and explained it from memory. Compare the explanation with the note.
Reply with exactly these sections:
## Right
What the student explained correctly (short bullets).
## Wrong or unclear
Statements that are incorrect or misleading, each with the correction. Write "Nothing" if none.
## Missing
The most important points that are missing, most important first (max. 5).
## Next step
One sentence: what to look at again.
Be encouraging but honest; judge the content, not the style.`
