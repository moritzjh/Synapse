import access from './access'
import app from './app'
import database from './database'
import editor from './editor'
import features from './features'
import security from './security'
import views from './views'

export const EN: Record<string, string> = { ...app, ...views, ...editor, ...database, ...features, ...access, ...security }
