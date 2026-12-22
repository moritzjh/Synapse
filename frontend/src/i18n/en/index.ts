import access from './access'
import app from './app'
import brain from './brain'
import database from './database'
import editor from './editor'
import features from './features'
import history from './history'
import publish from './publish'
import security from './security'
import sources from './sources'
import study from './study'
import views from './views'

export const EN: Record<string, string> = { ...app, ...views, ...editor, ...database, ...features, ...access, ...history, ...study, ...sources, ...security, ...brain, ...publish }
