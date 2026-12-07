import { useCallback, useEffect, useState } from 'react'
import { api, cardApi, examApi, semanticApi, type Exam, type Status, type Tree } from './api'
import Sidebar from './components/Sidebar'
import NotePage from './components/Editor'
import GraphView from './components/GraphView'
import Review from './components/Review'
import Exams from './components/Exams'
import FolderPage from './components/FolderPage'
import ImportHub from './import/ImportHub'
import UpdateBanner from './components/UpdateBanner'
import Settings from './components/Settings'
import Explain from './components/Explain'
import Confuse from './components/Confuse'
import type { StudyScope } from './components/Review'
import { t } from './i18n'

export type View =
  | { kind: 'note'; id: number }
  | { kind: 'graph'; focus?: number }
  | { kind: 'review'; exam?: number; scope?: StudyScope }
  | { kind: 'folder'; path: string }
  | { kind: 'explain'; id: number }
  | { kind: 'confuse'; exam?: number; scope?: StudyScope }
  | { kind: 'exams' }
  | { kind: 'settings' }
  | { kind: 'home' }

export default function App() {
  const [tree, setTree] = useState<Tree>({ folders: [], notes: [] })
  const notes = tree.notes
  const [exams, setExams] = useState<Exam[]>([])
  const [view, setView] = useState<View>({ kind: 'home' })
  const [due, setDue] = useState(0)
  const [status, setStatus] = useState<Status | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [importing, setImporting] = useState(false)

  const refreshMeta = useCallback(() => {
    cardApi.stats().then((s) => setDue(s.due + s.new)).catch(() => {})
    semanticApi.status().then(setStatus).catch(() => {})
    examApi.list().then(setExams).catch(() => {})
  }, [])

  const refresh = useCallback(async () => {
    try {
      setTree(await api.tree())
      setError(null)
      refreshMeta()
    } catch (e) {
      setError(t('Backend nicht erreichbar ({message})', { message: (e as Error).message }))
    }
  }, [refreshMeta])

  useEffect(() => {
    refresh()
    // Picks up notes edited in Obsidian or created through MCP.
    const t = setInterval(refresh, 5000)
    return () => clearInterval(t)
  }, [refresh])

  const openNote = (id: number) => setView({ kind: 'note', id })
  const openFolder = (path: string) => setView({ kind: 'folder', path })
  const study = (path: string, name: string) => setView({ kind: 'review', scope: { path, name } })

  const createNote = async (title = '', where: { folder?: string; parentId?: number } = {}) => {
    const note = await api.createNote(title, '', where)
    await refresh()
    openNote(note.id)
    return note
  }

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

  return (
    <div className="app">
      <Sidebar
        tree={tree}
        view={view}
        due={due}
        status={status}
        onNavigate={setView}
        onCreateNote={(where) => createNote('', where)}
        onDeleteNote={deleteNote}
        onStudy={study}
        onImport={() => setImporting(true)}
        onChanged={refresh}
      />
      {importing && (
        <ImportHub
          onClose={() => {
            setImporting(false)
            refresh()
          }}
          onDone={(folder) => {
            setImporting(false)
            refresh().then(() => openFolder(folder))
          }}
        />
      )}
      <main className="main">
        <UpdateBanner />
        {error && <div className="error-bar">{error}</div>}
        {view.kind === 'note' ? (
          <NotePage
            key={view.id}
            noteId={view.id}
            notes={notes}
            tree={tree}
            exams={exams.filter((e) => e.notes.some((n) => n.id === view.id))}
            onOpenFolder={openFolder}
            onStudy={study}
            onSaved={refresh}
            onOpenLink={openByTitle}
            onOpenNote={openNote}
            onDelete={deleteNote}
            onCreateSubpage={(title) => api.createNote(title, '', { parentId: view.id }).then(async (n) => (await refresh(), n))}
            onLocalGraph={() => setView({ kind: 'graph', focus: view.id })}
            onExplain={() => setView({ kind: 'explain', id: view.id })}
          />
        ) : view.kind === 'explain' && notes.some((n) => n.id === view.id) ? (
          <Explain key={view.id} note={notes.find((n) => n.id === view.id)!} onOpenNote={openNote} onStudy={study} />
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
            onCreateNote={(where) => createNote('', where)}
            onStudy={study}
            onChanged={refresh}
          />
        ) : view.kind === 'settings' ? (
          <Settings onImport={() => setImporting(true)} />
        ) : view.kind === 'exams' ? (
          <Exams exams={exams} notes={notes} onChanged={refreshMeta} onStudy={(exam) => setView({ kind: 'review', exam })} />
        ) : (
          <div className="empty-state">
            <p>{t('Wähle eine Notiz oder lege eine neue an.')}</p>
            <button className="btn" onClick={() => createNote()}>{t('Neue Notiz')}</button>
          </div>
        )}
      </main>
    </div>
  )
}
