import { request, type Mask } from '../api'
import { locale } from '../i18n'

/** A text, or one text per gap / covered area. */
export type Answer = string | string[]
/** 0 wrong, 1 partly, 2 right */
export type Grade = 0 | 1 | 2

export interface MockSummary {
  id: number
  exam_id: number
  started_at: number
  ends_at: number | null
  finished_at: number | null
  /** the results were passed on to the review schedule */
  scheduled: boolean
  can_schedule: boolean
  questions: number
  graded: number
  /** 0..1 once every question is graded */
  score: number | null
}

export interface MockItem {
  position: number
  kind: 'basic' | 'reverse' | 'list' | 'cloze' | 'occlusion'
  front: string
  answer: Answer
  /** Solutions (back, items, cloze, label) are only there after the test. */
  data: {
    back?: string
    items?: string[]
    count?: number
    segments?: { text?: string; gap?: true; cloze?: string }[]
    src?: string
    masks?: Mask[]
  }
  note_id?: number
  note_title?: string
  note_exists?: boolean
  grade?: Grade | null
  automatic?: boolean
}

export interface MockTest extends MockSummary {
  exam_name: string
  remaining_ms: number | null
  items: MockItem[]
}

const send = (method: string, body: unknown = {}) => ({ method, body: JSON.stringify(body) })

export const mockApi = {
  list: (exam: number) => request<{ available: number; tests: MockSummary[] }>(`/exams/${exam}/tests`),
  start: (exam: number, questions: number, minutes: number) => request<MockTest>(`/exams/${exam}/tests`, send('POST', { questions, minutes })),
  get: (id: number) => request<MockTest>(`/tests/${id}`),
  /** `keepalive` lets the last answer through while the page closes. */
  answer: (id: number, position: number, answer: Answer) => request<void>(`/tests/${id}/answer`, { ...send('PUT', { position, answer }), keepalive: true }),
  finish: (id: number) => request<MockTest>(`/tests/${id}/finish`, send('POST')),
  grade: (id: number, grades: { position: number; grade: Grade }[]) => request<MockSummary>(`/tests/${id}/grades`, send('PUT', { grades })),
  schedule: (id: number) => request<{ updated: number; skipped: number }>(`/tests/${id}/schedule`, send('POST')),
  remove: (id: number) => request<void>(`/tests/${id}`, { method: 'DELETE' }),
}

export const percent = (x: number) => x.toLocaleString(locale, { style: 'percent', maximumFractionDigits: 0 })

export const isBlank = (a: Answer) => (typeof a === 'string' ? !a.trim() : a.every((x) => !x.trim()))
