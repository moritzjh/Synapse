import { useCallback, useEffect, useRef, useState } from 'react'
import { t } from '../i18n'
import { CanvasError, canvasApi } from './api'
import { boardText, EMPTY, mergeBoards, parseBoard, type Board } from './model'

export type SaveState = 'saved' | 'dirty' | 'saving' | 'error' | 'gone'

const SAVE_DELAY_MS = 500
const MAX_UNDO = 200

/**
 * The canvas file: loading, undo, and saving a moment after a change. If somebody else changed the file
 * meanwhile (Obsidian, another device), both sides' changes are put together. Only when both changed the
 * same card, theirs is kept as a second file.
 */
export function useBoard(path: string, updatedAt: number | undefined, onSaved: () => void) {
  const [board, setBoard] = useState<Board | null>(null)
  const [state, setState] = useState<SaveState>('saved')
  const [problem, setProblem] = useState<'unreadable' | 'missing' | null>(null)
  const [notice, setNotice] = useState<string | null>(null)
  const [steps, setSteps] = useState({ undo: 0, redo: 0 })
  const now = useRef<Board>(EMPTY)
  const synced = useRef({ board: EMPTY, hash: '', at: 0 }) // what is in the file as far as we know
  const past = useRef<Board[]>([])
  const future = useRef<Board[]>([])
  const timer = useRef<ReturnType<typeof setTimeout>>(undefined)
  const running = useRef<Promise<void>>(Promise.resolve())
  const saved = useRef(onSaved)
  saved.current = onSaved

  const show = useCallback((b: Board) => {
    now.current = b
    setBoard(b)
    setSteps({ undo: past.current.length, redo: future.current.length })
  }, [])

  const load = useCallback(async () => {
    try {
      const f = await canvasApi.get(path)
      const b = f.readable ? parseBoard(f.text) : null
      if (now.current !== synced.current.board) return // changed here while it was loading: saving will put both together
      if (!b) return setProblem('unreadable')
      // only our own save, seen late: the steps to undo stay
      if (f.hash === synced.current.hash) return void (synced.current.at = f.updated_at)
      synced.current = { board: b, hash: f.hash, at: f.updated_at }
      past.current = []
      future.current = []
      setProblem(null)
      show(b)
    } catch (e) {
      if (e instanceof CanvasError && e.status === 404) setProblem('missing')
      else setTimeout(() => synced.current.hash || void load(), 3000)
    }
  }, [path, show])
  useEffect(() => void load(), [load])

  const save = useCallback(async () => {
    clearTimeout(timer.current)
    const mine = now.current
    if (mine === synced.current.board || !synced.current.hash) return
    setState('saving')
    try {
      let send = mine
      let base = synced.current.hash
      let copy = false
      for (let tries = 0; ; tries++) {
        try {
          const r = await canvasApi.save(path, boardText(send), base, copy)
          synced.current = { board: send, hash: r.hash, at: r.updated_at }
          break
        } catch (e) {
          if (!(e instanceof CanvasError) || e.status !== 409 || tries > 3) throw e
          const theirs = await canvasApi.get(path)
          const other = theirs.readable ? parseBoard(theirs.text) : null
          base = theirs.hash
          copy = !other
          if (other) {
            const merged = mergeBoards(synced.current.board, mine, other)
            send = merged.board
            copy = merged.conflict
            // with `copy` the file must not be the one we name, so that the server puts it aside
            if (copy) base = ''
          }
          if (copy) setNotice(t('Diese Leinwand wurde gleichzeitig woanders geändert. Die andere Fassung liegt daneben als „… (conflict)“.'))
        }
      }
      if (send !== mine) {
        // changes made while saving stay on top of what came from the other side
        const next = now.current === mine ? send : mergeBoards(mine, now.current, send).board
        past.current = []
        future.current = []
        show(next)
      }
      setState(now.current === synced.current.board ? 'saved' : 'dirty')
      saved.current()
      if (now.current !== synced.current.board) timer.current = setTimeout(() => void flushRef.current(), SAVE_DELAY_MS)
    } catch (e) {
      if (e instanceof CanvasError && e.status === 404) return setState('gone')
      setState('error')
      timer.current = setTimeout(() => void flushRef.current(), 4000)
    }
  }, [path, show])

  const flush = useCallback(() => (running.current = running.current.then(save, save)), [save])
  const flushRef = useRef(flush)
  flushRef.current = flush
  useEffect(() => () => void flush(), [flush])

  // changed elsewhere, seen in the folder tree
  useEffect(() => {
    if (updatedAt && synced.current.at && updatedAt !== synced.current.at && now.current === synced.current.board) void load()
  }, [updatedAt, load])

  useEffect(() => {
    const onHide = () => {
      if (now.current !== synced.current.board && synced.current.hash) canvasApi.save(path, boardText(now.current), synced.current.hash, true, true).catch(() => {})
    }
    window.addEventListener('pagehide', onHide)
    return () => window.removeEventListener('pagehide', onHide)
  }, [path])

  const changed = useCallback(() => {
    setState('dirty')
    clearTimeout(timer.current)
    timer.current = setTimeout(() => void flushRef.current(), SAVE_DELAY_MS)
  }, [])

  /** Makes a change that can be undone. */
  const commit = useCallback((next: Board | ((b: Board) => Board)) => {
    const b = typeof next === 'function' ? next(now.current) : next
    if (b === now.current) return
    past.current = [...past.current.slice(-MAX_UNDO), now.current]
    future.current = []
    show(b)
    changed()
  }, [show, changed])

  const step = useCallback((from: typeof past, to: typeof past) => {
    const b = from.current.pop()
    if (!b) return
    to.current.push(now.current)
    show(b)
    changed()
  }, [show, changed])
  const undo = useCallback(() => step(past, future), [step])
  const redo = useCallback(() => step(future, past), [step])

  /** The file is gone, but what is on the screen is not. */
  const saveAsNew = async (folder: string, title: string) => (await canvasApi.create(folder, title, boardText(now.current))).path

  return { board, state, problem, notice, dismiss: () => setNotice(null), commit, undo, redo, steps, flush, saveAsNew, current: now }
}
