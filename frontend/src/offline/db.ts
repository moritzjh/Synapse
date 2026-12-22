/**
 * What this device keeps for the time without a connection, in IndexedDB (it also works on plain http).
 *
 *   meta    pack (when, which vault, the list of notes …), fresh (new cards begun per day)
 *   cards   the cards of the next days, by ref
 *   texts   the notes: {id, updated_at, content, images}
 *   images  /uploads/… → Blob
 *   outbox  ratings and thoughts that Synapse has not confirmed yet
 */
export type Store = 'meta' | 'cards' | 'texts' | 'images' | 'outbox'
/** Copies of what is on the computer. The outbox is not one of them: it exists only here. */
export const COPIES: Store[] = ['meta', 'cards', 'texts', 'images']

const KEYS: Record<Store, string | undefined> = { meta: undefined, cards: 'ref', texts: 'id', images: undefined, outbox: 'key' }

let opening: Promise<IDBDatabase> | undefined

function open(): Promise<IDBDatabase> {
  opening ??= new Promise<IDBDatabase>((resolve, reject) => {
    const req = indexedDB.open('synapse-offline', 1)
    req.onupgradeneeded = () => {
      for (const [name, keyPath] of Object.entries(KEYS)) req.result.createObjectStore(name, keyPath ? { keyPath } : undefined)
    }
    req.onsuccess = () => {
      const db = req.result
      // a newer version in another tab, or the browser took the storage away: open it again when it is needed
      db.onversionchange = () => db.close()
      db.onclose = () => (opening = undefined)
      resolve(db)
    }
    req.onerror = () => reject(req.error)
    req.onblocked = () => reject(new Error('blocked'))
  })
  opening.catch(() => (opening = undefined))
  return opening
}

/** Runs `work` in one transaction: all of it is saved, or nothing. */
export async function tx<T>(stores: Store[], mode: IDBTransactionMode, work: (store: (name: Store) => IDBObjectStore) => T): Promise<T> {
  const db = await open()
  return new Promise((resolve, reject) => {
    const t = db.transaction(stores, mode)
    const out = work((name) => t.objectStore(name))
    t.oncomplete = () => resolve(out)
    t.onerror = () => reject(t.error)
    t.onabort = () => reject(t.error ?? new Error('aborted'))
  })
}

async function ask<T>(store: Store, make: (s: IDBObjectStore) => IDBRequest<T>): Promise<T> {
  const req = await tx([store], 'readonly', (s) => make(s(store)))
  return req.result
}

export const get = <T>(store: Store, key: IDBValidKey) => ask<T | undefined>(store, (s) => s.get(key))
export const all = <T>(store: Store) => ask<T[]>(store, (s) => s.getAll())
export const keys = (store: Store) => ask(store, (s) => s.getAllKeys())

export const empty = (stores: Store[]) => tx(stores, 'readwrite', (s) => stores.forEach((name) => s(name).clear()))
