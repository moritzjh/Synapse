import { Suspense, useCallback, useEffect, useMemo, useRef, useState } from 'react'
import { api, cardApi, examApi, semanticApi, type Exam, type Status, type Tree } from './api'
import Sidebar from './components/Sidebar'
import FolderPage from './components/FolderPage'
import { RecoveredNotice } from './backups/BackupSection'
import UpdateBanner from './components/UpdateBanner'
import Home from './home/Home'
import type { SettingsTab } from './components/Settings'
import Palette, { type Command } from './components/Palette'
import { rememberNote, usePaletteKey } from './components/search'
import type { StudyScope } from './components/Review'
import { Icon } from './components/Icons'
import { growAreas } from './components/areas'
import { clock, isoDay } from './components/daily'
import { PdfLinks } from './ask/PdfViewer'
import { readNewPdfs } from './ask/pdfText'
import type { Jump } from './ask/jump'
import { refreshBrain, useBrain } from './brain/api'
import Capture, { openCapture } from './brain/Capture'
import { canvasApi } from './canvas/api'
import { canvasTitle } from './canvas/names'
import { NeedsConnection, OfflineLine, OfflineNote, OfflineNotes } from './offline/ui'
import { localQueue, localTree } from './offline/pack'
import { current as connection, useOffline } from './offline/state'
import OfflineSection from './offline/OfflineSection'
import { useMedia } from './useMedia'
import { t } from './i18n'
import { later, preload } from './later'

// What the first page does not need comes afterwards, see later.ts
const Review = later(() => import('./components/Review'))
const NotePage = later(() => import('./components/Editor'))
const Settings = later(() => import('./components/Settings'))
const GraphView = later(() => import('./components/GraphView'))
const AskPage = later(() => import('./ask/AskPage'))
const Exams = later(() => import('./components/Exams'))
const MockExam = later(() => import('./components/MockExam'))
const ImportHub = later(() => import('./import/ImportHub'))
const Explain = later(() => import('./components/Explain'))
const Confuse = later(() => import('./components/Confuse'))
const Trash = later(() => import('./history/Trash'))
const BrainPage = later(() => import('./brain/BrainPage'))
const InboxPage = later(() => import('./brain/InboxPage'))
const WikiPage = later(() => import('./wiki/WikiPage'))
const CanvasPage = later(() => import('./canvas/CanvasPage'))

export type View =
  | { kind: 'note'; id: number; history?: boolean; jump?: Jump }
  | { kind: 'canvas'; path: string }
  | { kind: 'ask' }
  | { kind: 'brain' }
  | { kind: 'inbox' }
  | { kind: 'wiki' }
  | { kind: 'graph'; focus?: number }
  | { kind: 'review'; exam?: number; scope?: StudyScope }
  | { kind: 'folder'; path: string }
  | { kind: 'explain'; id: number }
  | { kind: 'confuse'; exam?: number; scope?: StudyScope }
  | { kind: 'exams' }
  | { kind: 'test'; exam: number }
  | { kind: 'settings'; tab?: SettingsTab }
  | { kind: 'trash' }
  | { kind: 'home' }

export default function App() {
  const [tree, setTree] = useState<Tree>({ folders: [], notes: [] })
  const [loaded, setLoaded] = useState(false) // before that, nobody knows whether there are notes
  const notes = tree.notes
  const [exams, setExams] = useState<Exam[]>([])
  const [view, setView] = useState<View>({ kind: 'home' })
  const [due, setDue] = useState(0)
  const [cards, setCards] = useState(0)
  const [status, setStatus] = useState<Status | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [importing, setImporting] = useState(false)
  // On a phone the sidebar is a drawer over the page, opened from the bar at the top.
  const phone = useMedia('(max-width: 720px)')
  const [drawer, setDrawer] = useState(false)
  useEffect(() => setDrawer(false), [view, importing])
  useEffect(() => {
    if (!drawer) return
    const close = (e: KeyboardEvent) => e.key === 'Escape' && setDrawer(false)
    window.addEventListener('keydown', close)
    return () => window.removeEventListener('keydown', close)
  }, [drawer])

  // Without a connection the page that is open stays as it is (something may be half written in it); what is opened
  // after that comes from this device.
  const { offline } = useOffline()
  const seen = useRef(false) // Synapse answered since the app was opened
  const live = useRef<View | null>(null)
  if (!offline && seen.current) live.current = view
  const local = offline && (view !== live.current || view.kind === 'home')
  const online = <A extends unknown[]>(run: (...a: A) => unknown) => (...a: A) => {
    if (connection().offline) setError(t('Das geht erst wieder mit Verbindung.'))
    else run(...a)
  }

  const refreshMeta = useCallback(() => {
    if (connection().offline) return void localQueue().then((q) => q && setDue(q.stats.due + q.stats.new)).catch(() => {})
    cardApi.stats().then((s) => (setDue(s.due + s.new), setCards(s.total))).catch(() => {})
    semanticApi.status().then(setStatus).catch(() => {})
    examApi.list().then(setExams).catch(() => {})
    void refreshBrain()
  }, [])

  const refresh = useCallback(async () => {
    try {
      setTree(await api.tree())
      setLoaded(true)
      seen.current = true
      setError(null)
      refreshMeta()
    } catch (e) {
      if (connection().offline) {
        const kept = await localTree().catch(() => null)
        if (!seen.current && kept) setTree(kept)
        setError(null)
        return refreshMeta()
      }
      setError(t('Backend nicht erreichbar ({message})', { message: (e as Error).message }))
    }
  }, [refreshMeta])

  useEffect(() => {
    refresh()
    // Picks up notes edited in Obsidian or created through MCP.
    const t = setInterval(refresh, 5000)
    return () => clearInterval(t)
  }, [refresh])

  // PDFs added since last time: read their text, so questions find it. Not on a phone, it would have to load them all.
  useEffect(() => {
    if (phone) return
    const timer = setTimeout(() => readNewPdfs().catch(() => {}), 8000)
    return () => clearTimeout(timer)
  }, [phone])

  useEffect(() => growAreas(notes.length, cards, exams.length), [notes.length, cards, exams.length])
  useEffect(() => (loaded ? preload() : undefined), [loaded])

  const openNote = (id: number) => setView({ kind: 'note', id })
  const openFolder = (path: string) => setView({ kind: 'folder', path })
  const study = (path: string, name: string) => setView({ kind: 'review', scope: { path, name } })

  const createNote = async (title = '', where: { folder?: string; parentId?: number } = {}) => {
    if (connection().offline) {
      openCapture()
      return
    }
    const note = await api.createNote(title, '', where)
    await refresh()
    openNote(note.id)
    return note
  }

  const createNoteRef = useRef(createNote)
  createNoteRef.current = createNote

  const openCanvas = (path: string) => setView({ kind: 'canvas', path })
  const createCanvas = async (folder = '') => {
    try {
      const { path } = await canvasApi.create(folder, t('Neue Leinwand'))
      await refresh()
      openCanvas(path)
    } catch {
      setError(t('Die Leinwand konnte nicht angelegt werden.'))
    }
  }
  const createCanvasRef = useRef(createCanvas)
  createCanvasRef.current = createCanvas
  const deleteCanvas = async (path: string) => {
    if (!confirm(t('„{name}“ löschen? (Die Datei landet im Papierkorb .trash)', { name: canvasTitle(path) }))) return
    await canvasApi.remove(path).catch(() => {})
    if (view.kind === 'canvas' && view.path === path) setView({ kind: 'folder', path: path.split('/').slice(0, -1).join('/') })
    await refresh()
  }

  const openDaily = async (date = isoDay()) => {
    try {
      const { id, created } = await api.openDaily(date, clock())
      // another device may have created it
      if (created || !notes.some((n) => n.id === id)) await refresh()
      openNote(id)
    } catch {
      setError(t('Die Tagesnotiz konnte nicht geöffnet werden.'))
    }
  }
  const openDailyRef = useRef(openDaily)
  openDailyRef.current = openDaily

  const openByTitle = async (title: string) => {
    const existing = notes.find((n) => n.title.toLowerCase() === title.toLowerCase())
    if (existing) openNote(existing.id)
    else await createNote(title)
  }

  const deleteNote = async (id: number) => {
    const folder = notes.find((n) => n.id === id)?.path.split('/').slice(0, -1).join('/')
    await api.deleteNote(id)
    if (view.kind === 'note' && view.id === id) setView(folder ? { kind: 'folder', path: folder } : { kind: 'home' })
    await refresh()
  }

  const [switching, setSwitching] = useState(false)
  usePaletteKey(() => setSwitching((s) => !s))
  const openId = view.kind === 'note' ? view.id : undefined
  useEffect(() => {
    if (openId) rememberNote(openId)
  }, [openId])
  const brain = useBrain()
  const commands = useMemo((): Command[] => [
    { id: 'home', title: t('Startseite'), icon: 'note', keywords: 'home start übersicht dashboard', run: () => setView({ kind: 'home' }) },
    { id: 'new', title: t('Neue Notiz'), icon: 'plus', keywords: 'new note notiz create anlegen', run: () => createNoteRef.current() },
    { id: 'canvas', title: t('Neue Leinwand'), icon: 'canvas', keywords: 'canvas leinwand board whiteboard mindmap', run: () => createCanvasRef.current() },
    { id: 'today', title: t('Tagesnotiz von heute'), icon: 'journal', keywords: 'today daily heute tagebuch journal', run: () => openDailyRef.current() },
    { id: 'study', title: t('Lernen'), icon: 'cards', keywords: 'study review karten cards lernen', run: () => setView({ kind: 'review' }) },
    { id: 'exams', title: t('Prüfungen'), icon: 'calendar', keywords: 'exams test probeprüfung mock klausur', run: () => setView({ kind: 'exams' }) },
    { id: 'graph', title: t('Graph'), icon: 'graph', keywords: 'graph map karte netz', run: () => setView({ kind: 'graph' }) },
    { id: 'ask', title: t('Notizen fragen'), icon: 'chat', keywords: 'ask fragen quellen sources pdf ki ai', run: () => setView({ kind: 'ask' }) },
    ...(brain.on ? [
      { id: 'capture', title: t('Gedanke festhalten'), icon: 'inbox' as const, keywords: 'capture inbox eingang gedanke idee idea link', run: openCapture },
      { id: 'brain', title: t('Zweites Gehirn'), icon: 'layers' as const, keywords: 'second brain projekte projects bereiche areas archiv archive übersicht overview', run: () => setView({ kind: 'brain' }) },
      { id: 'inbox', title: t('Eingang sortieren'), icon: 'inbox' as const, keywords: 'inbox process eingang sortieren', run: () => setView({ kind: 'inbox' }) },
    ] : []),
    ...(brain.wiki ? [{ id: 'wiki', title: t('KI-Wiki'), icon: 'book' as const, keywords: 'ai wiki ki', run: () => setView({ kind: 'wiki' }) }] : []),
    { id: 'import', title: t('Importieren'), icon: 'import', keywords: 'import anki quizlet notion obsidian remnote word excel pdf', run: () => !connection().offline && setImporting(true) },
    { id: 'settings', title: t('Einstellungen'), icon: 'gear', keywords: 'settings options sprache language', run: () => setView({ kind: 'settings' }) },
  ], [brain.on, brain.wiki])

  const folderName = (path: string) => path.split('/').pop() || t('Notizen')
  const heading =
    view.kind === 'note' || view.kind === 'explain' ? notes.find((n) => n.id === view.id)?.title.trim() || t('Ohne Titel')
    : view.kind === 'folder' ? folderName(view.path)
    : view.kind === 'canvas' ? canvasTitle(view.path)
    : view.kind === 'graph' ? t('Graph')
    : view.kind === 'review' || view.kind === 'confuse' ? t('Lernen')
    : view.kind === 'exams' ? t('Prüfungen')
    : view.kind === 'test' ? t('Probeprüfung')
    : view.kind === 'ask' ? t('Notizen fragen')
    : view.kind === 'brain' ? t('Zweites Gehirn')
    : view.kind === 'inbox' ? t('Eingang')
    : view.kind === 'wiki' ? t('KI-Wiki')
    : view.kind === 'settings' ? t('Einstellungen')
    : view.kind === 'trash' ? t('Papierkorb')
    : 'Synapse'

  return (
    <div className={`app ${phone ? 'phone' : ''} ${phone && drawer ? 'drawer-open' : ''}`}>
      {phone && drawer && <div className="scrim" onClick={() => setDrawer(false)} />}
      <Sidebar
        phone={phone}
        hidden={phone && !drawer}
        tree={tree}
        view={view}
        due={due}
        status={status}
        onNavigate={setView}
        onCreateNote={(where) => createNote('', where)}
        onDeleteNote={online(deleteNote)}
        onCreateCanvas={online(createCanvas)}
        onDeleteCanvas={online(deleteCanvas)}
        onStudy={study}
        onImport={online(() => setImporting(true))}
        onToday={online(() => openDaily())}
        onSwitch={() => setSwitching(true)}
        onChanged={refresh}
      />
      {importing && (
        <Suspense><ImportHub
          onClose={() => {
            setImporting(false)
            refresh()
          }}
          onDone={(folder) => {
            setImporting(false)
            refresh().then(() => openFolder(folder))
          }}
        /></Suspense>
      )}
      {switching && (
        <Palette notes={notes} canvases={tree.canvases ?? []} current={openId} commands={commands} onOpenNote={openNote} onOpenCanvas={openCanvas} onCreate={createNote} onClose={() => setSwitching(false)} />
      )}
      <main className="main">
        {phone && (
          <header className="phone-bar">
            <button className="icon-btn" aria-label={t('Menü')} aria-expanded={drawer} onClick={() => setDrawer(true)}>
              <Icon name="menu" />
            </button>
            <b>{heading}</b>
            <button className="icon-btn" aria-label={t('Schnellsuche')} onClick={() => setSwitching(true)}>
              <Icon name="search" />
            </button>
            {brain.on && (
              <button className="icon-btn" aria-label={t('Gedanke festhalten')} onClick={openCapture}>
                <Icon name="inbox" />
              </button>
            )}
            <button className="icon-btn" aria-label={t('Neue Notiz')} onClick={() => createNote()}>
              <Icon name="plus" />
            </button>
          </header>
        )}
        <OfflineLine />
        <UpdateBanner />
        <RecoveredNotice />
        {error && <div className="error-bar">{error}</div>}
        <Suspense fallback={<div className="scroll" />}>
        {local && view.kind === 'note' ? (
          <OfflineNote key={view.id} id={view.id} tree={tree} onOpenNote={openNote} />
        ) : local && (view.kind === 'home' || view.kind === 'folder') ? (
          <OfflineNotes tree={tree} home={view.kind === 'home'} path={view.kind === 'folder' ? view.path : ''} onNote={openNote} onFolder={openFolder} onStudy={() => setView({ kind: 'review' })} />
        ) : local && view.kind === 'settings' ? (
          <div className="scroll"><div className="page settings-page"><h1>{t('Einstellungen')}</h1><OfflineSection /><p className="muted">{t('Die übrigen Einstellungen brauchen eine Verbindung.')}</p></div></div>
        ) : local && view.kind !== 'review' ? (
          <NeedsConnection />
        ) : view.kind === 'note' ? (
          <NotePage
            key={view.id}
            noteId={view.id}
            notes={notes}
            tree={tree}
            exams={exams.filter((e) => e.notes.some((n) => n.id === view.id))}
            onOpenDaily={openDaily}
            onOpenFolder={openFolder}
            onStudy={study}
            onSaved={refresh}
            onOpenLink={openByTitle}
            onOpenNote={openNote}
            onDelete={deleteNote}
            onCreateSubpage={(title) => api.createNote(title, '', { parentId: view.id }).then(async (n) => (await refresh(), n))}
            onLocalGraph={() => setView({ kind: 'graph', focus: view.id })}
            onSettings={() => setView({ kind: 'settings', tab: 'learn' })}
            onExplain={() => setView({ kind: 'explain', id: view.id })}
            showHistory={view.history}
            onHistoryClosed={() => view.history && setView({ kind: 'note', id: view.id })}
            jump={view.jump}
            onBackToAsk={() => setView({ kind: 'ask' })}
          />
        ) : view.kind === 'canvas' ? (
          <CanvasPage
            key={view.path}
            path={view.path}
            tree={tree}
            phone={phone}
            onOpenNote={openNote}
            onOpenCanvas={openCanvas}
            onOpenFolder={openFolder}
            onDelete={deleteCanvas}
            onMoved={(path) => refresh().then(() => openCanvas(path))}
            onChanged={refresh}
          />
        ) : view.kind === 'explain' && notes.some((n) => n.id === view.id) ? (
          <Explain key={view.id} note={notes.find((n) => n.id === view.id)!} onOpenNote={openNote} onStudy={study} />
        ) : view.kind === 'ask' ? (
          <AskPage
            tree={tree}
            onOpenSource={(id, jump) => setView({ kind: 'note', id, jump })}
            onOpenNote={openNote}
            onSettings={() => setView({ kind: 'settings', tab: 'ai' })}
            onChanged={refresh}
          />
        ) : view.kind === 'brain' ? (
          <BrainPage onOpenFolder={openFolder} onInbox={() => setView({ kind: 'inbox' })} onSettings={() => setView({ kind: 'settings', tab: 'learn' })} onChanged={refresh} />
        ) : view.kind === 'inbox' ? (
          <InboxPage onOpenNote={openNote} onBack={() => setView({ kind: 'brain' })} onChanged={refresh} />
        ) : view.kind === 'wiki' ? (
          <WikiPage tree={tree} onOpenNote={openNote} onSettings={() => setView({ kind: 'settings', tab: 'ai' })} onChanged={refresh} />
        ) : view.kind === 'confuse' ? (
          <Confuse
            exam={view.exam}
            scope={view.scope}
            onBack={() => setView({ kind: 'review', exam: view.exam, scope: view.scope })}
            onOpenNote={openNote}
            onChanged={refreshMeta}
          />
        ) : view.kind === 'graph' ? (
          <GraphView key={view.focus ?? 0} focus={view.focus} onOpen={openNote} onFocus={(focus) => setView({ kind: 'graph', focus })} onStudy={study} exams={exams} />
        ) : view.kind === 'review' ? (
          <Review key={`${view.exam ?? 0}:${view.scope?.path ?? ''}`} exam={view.exam} scope={view.scope} exams={exams} onExam={(exam) => setView({ kind: 'review', exam })} onOpenNote={openNote} onChanged={refreshMeta} onConfuse={() => setView({ kind: 'confuse', exam: view.exam, scope: view.scope })} />
        ) : view.kind === 'folder' ? (
          <FolderPage
            path={view.path}
            tree={tree}
            onFolder={openFolder}
            onNote={openNote}
            onCanvas={openCanvas}
            onCreateCanvas={createCanvas}
            onCreateNote={(where) => createNote('', where)}
            onStudy={study}
            onChanged={refresh}
          />
        ) : view.kind === 'trash' ? (
          <Trash onChanged={refresh} onOpenNote={openNote} />
        ) : view.kind === 'settings' ? (
          <Settings key={view.tab} tab={view.tab} tree={tree} onChanged={refresh} onImport={() => setImporting(true)} onOpenNote={openNote} onOpenCanvas={openCanvas} />
        ) : view.kind === 'exams' ? (
          <Exams exams={exams} notes={notes} onChanged={refreshMeta} onStudy={(exam) => setView({ kind: 'review', exam })} onTest={(exam) => setView({ kind: 'test', exam })} />
        ) : view.kind === 'test' ? (
          <MockExam key={view.exam} examId={view.exam} exam={exams.find((e) => e.id === view.exam)} notes={notes} onBack={() => setView({ kind: 'exams' })} onOpenNote={openNote} onStudy={study} onChanged={refreshMeta} />
        ) : loaded && (
          <Home
            notes={notes}
            exams={exams}
            onOpenNote={openNote}
            onCreateNote={() => createNote()}
            onStudy={(exam) => setView({ kind: 'review', exam })}
            onExams={() => setView({ kind: 'exams' })}
            onImport={() => setImporting(true)}
            onChanged={refresh}
          />
        )}
        </Suspense>
      </main>
      <PdfLinks notes={notes} onOpenNote={openNote} onSettings={() => setView({ kind: 'settings', tab: 'ai' })} onChanged={refresh} />
      <Capture onOpenNote={openNote} onSaved={refresh} />
    </div>
  )
}
