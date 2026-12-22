import { useEffect, useRef, useState } from 'react'
import App from '../App'
import { getSession, onSignedOut, pair, takePairCode, type Session } from '../auth'
import { awake, locked as forgetCopies, start as startOffline } from '../offline'
import { current } from '../offline/state'
import Login from './Login'

interface Start {
  /** null = Synapse could not be reached. */
  session: Session | null
  error?: string
}

/** Uses up a scanned code if this browser is not connected yet. */
async function start(): Promise<Start> {
  const code = takePairCode()
  await awake
  try {
    // with copies on this device there is something to show, so do not wait long for a slow connection
    const slow = new Promise<never>((_, fail) => current().since && setTimeout(() => fail(new Error('slow')), 4000))
    const session = await Promise.race([getSession(), slow])
    if (!code || !session.required || session.authenticated) return { session }
    try {
      await pair(code)
    } catch (e) {
      return { session, error: (e as Error).message }
    }
    return { session: await getSession() }
  } catch {
    return { session: null }
  }
}

// once per page load (a code works only once, effects may run twice)
let first: Promise<Start> | undefined

/** Shows the app, or the sign-in page where Synapse asks for it. */
export default function Gate() {
  const [ready, setReady] = useState(false)
  const [signIn, setSignIn] = useState<{ password: boolean; error?: string } | null>(null)
  const asking = useRef(false)

  useEffect(() => {
    const show = ({ session, error }: Start) => {
      const locked = !!session?.required && !session.authenticated
      setSignIn(locked ? { password: session.password, error } : null)
      if (locked) void forgetCopies()
      else startOffline()
      // Not reachable: the app says so itself and keeps trying; its first 401 leads back here.
      if (!locked) setReady(true)
    }
    first ??= start()
    first.then(show)
    const recheck = async () => {
      if (asking.current) return
      asking.current = true
      show(await start())
      asking.current = false
    }
    const off = onSignedOut(recheck)
    // the QR code was scanned while Synapse is already open in this tab
    const hash = () => location.hash.startsWith('#pair=') && recheck()
    window.addEventListener('hashchange', hash)
    return () => {
      off()
      window.removeEventListener('hashchange', hash)
    }
  }, [])

  return (
    <>
      {/* stays mounted below the sign-in page, so nothing typed gets lost */}
      {ready && <div className="gate-app" inert={!!signIn}><App /></div>}
      {signIn && (
        <Login
          password={signIn.password}
          error={signIn.error}
          onDone={() => {
            startOffline()
            setSignIn(null)
            setReady(true)
          }}
        />
      )}
    </>
  )
}
