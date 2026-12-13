import { useCallback, useEffect, useState } from 'react'
import { onAuthStateChanged, signOut, type User } from 'firebase/auth'
import { limitToLast, onValue, query, ref } from 'firebase/database'
import { auth, db, type GoatLocation, type GoatStatus, type HistoryPoint } from './firebase.ts'
import Login from './Login.tsx'
import PwaPrompt from './PwaPrompt.tsx'
import './App.css'

const NAMES_KEY = 'goat-tracker:names'
const OFFLINE_AFTER_MS = 2 * 60 * 1000 // no packet for 2 minutes = offline
const HISTORY_POINTS = 10

function loadNames(): Record<string, string> {
  try {
    return JSON.parse(localStorage.getItem(NAMES_KEY) ?? '{}') as Record<string, string>
  } catch {
    return {}
  }
}

// Lists goat ids without downloading their (possibly large) history.
async function fetchGoatIds(user: User): Promise<string[]> {
  const token = await user.getIdToken()
  const res = await fetch(`${db.app.options.databaseURL}/goats.json?shallow=true&auth=${encodeURIComponent(token)}`)
  if (!res.ok) throw new Error(`Firebase returned ${res.status}`)
  const data = (await res.json()) as Record<string, true> | null
  return Object.keys(data ?? {}).sort((a, b) => a.localeCompare(b, undefined, { numeric: true }))
}

function useNow(intervalMs: number) {
  const [now, setNow] = useState(Date.now)
  useEffect(() => {
    const id = setInterval(() => setNow(Date.now()), intervalMs)
    return () => clearInterval(id)
  }, [intervalMs])
  return now
}

function timeAgo(ms: number, now: number): string {
  const s = Math.max(0, Math.round((now - ms) / 1000))
  if (s < 60) return `${s}s ago`
  if (s < 3600) return `${Math.floor(s / 60)} min ago`
  if (s < 86400) return `${Math.floor(s / 3600)} h ago`
  return new Date(ms).toLocaleString()
}

const mapsUrl = (lat: number, lon: number) => `https://www.google.com/maps?q=${lat},${lon}`

function GoatCard({ id, name, onRename, now }: { id: string; name: string; onRename: () => void; now: number }) {
  const [status, setStatus] = useState<GoatStatus | null>(null)
  const [location, setLocation] = useState<GoatLocation | null>(null)
  const [history, setHistory] = useState<HistoryPoint[]>([])
  const [showHistory, setShowHistory] = useState(false)

  useEffect(() => {
    const offStatus = onValue(ref(db, `goats/${id}/status`), (s) => setStatus(s.val()))
    const offLocation = onValue(ref(db, `goats/${id}/location`), (s) => setLocation(s.val()))
    return () => {
      offStatus()
      offLocation()
    }
  }, [id])

  useEffect(() => {
    if (!showHistory) return
    return onValue(query(ref(db, `goats/${id}/history`), limitToLast(HISTORY_POINTS)), (s) => {
      const points = Object.values((s.val() ?? {}) as Record<string, HistoryPoint>)
      setHistory(points.reverse()) // newest first
    })
  }, [id, showHistory])

  const online = status != null && now - status.lastSeen < OFFLINE_AFTER_MS

  return (
    <li className="goat-card">
      <div className="goat-card-head">
        <div>
          <strong>{name}</strong>
          <small>ID {id}</small>
        </div>
        <span className={`badge ${online ? 'online' : 'offline'}`}>{online ? 'Online' : 'Offline'}</span>
      </div>

      {status && (
        <p className="meta">
          Last seen {timeAgo(status.lastSeen, now)} · GPS {status.fix ? `fix, ${status.sats} sats` : 'no fix'} · Signal{' '}
          {status.rssi} dBm / SNR {status.snr}
        </p>
      )}

      {location ? (
        <div className="location">
          <div>
            <div className="coords">
              {location.lat.toFixed(6)}, {location.lon.toFixed(6)}
            </div>
            <small>
              {location.speed.toFixed(1)} km/h · alt {Math.round(location.alt)} m · updated {timeAgo(location.updatedAt, now)}
            </small>
          </div>
          <a className="button" href={mapsUrl(location.lat, location.lon)} target="_blank" rel="noreferrer">
            Map
          </a>
        </div>
      ) : (
        <p className="meta">No GPS position received yet.</p>
      )}

      <div className="card-actions">
        <button className="secondary" onClick={() => setShowHistory((v) => !v)}>
          {showHistory ? 'Hide history' : 'History'}
        </button>
        <button className="secondary" onClick={onRename}>
          Rename
        </button>
      </div>

      {showHistory && (
        <ol className="history">
          {history.length === 0 && <li>No history yet.</li>}
          {history.map((p) => (
            <li key={p.gpsTime}>
              <a href={mapsUrl(p.lat, p.lon)} target="_blank" rel="noreferrer">
                {new Date(p.gpsTime).toLocaleTimeString()}
              </a>{' '}
              · {p.lat.toFixed(5)}, {p.lon.toFixed(5)} · {p.speed.toFixed(1)} km/h
            </li>
          ))}
        </ol>
      )}
    </li>
  )
}

function Dashboard({ user }: { user: User }) {
  const [ids, setIds] = useState<string[]>([])
  const [names, setNames] = useState<Record<string, string>>(loadNames)
  const [error, setError] = useState<string | null>(null)
  const [loading, setLoading] = useState(true)
  const now = useNow(10_000)

  const refresh = useCallback(() => {
    fetchGoatIds(user)
      .then((list) => {
        setIds(list)
        setError(null)
      })
      .catch((e: unknown) => setError(e instanceof Error ? e.message : String(e)))
      .finally(() => setLoading(false))
  }, [user])

  useEffect(() => {
    refresh()
    const id = setInterval(refresh, 60_000) // pick up newly added goats
    return () => clearInterval(id)
  }, [refresh])

  useEffect(() => {
    localStorage.setItem(NAMES_KEY, JSON.stringify(names))
  }, [names])

  const rename = (id: string) => {
    const next = window.prompt(`Name for goat ${id}`, names[id] ?? '')
    if (next === null) return
    setNames((n) => ({ ...n, [id]: next.trim() }))
  }

  return (
    <>
      <div className="toolbar">
        <p className="count">
          {loading ? 'Loading…' : `${ids.length} goat${ids.length === 1 ? '' : 's'}`}
        </p>
        <button className="secondary" onClick={refresh}>
          Refresh
        </button>
      </div>

      {error && <p className="error">Could not load goats: {error}</p>}
      {!loading && !error && ids.length === 0 && (
        <p className="meta">No goats yet. Data appears here once the ESP32 sends its first packet.</p>
      )}

      <ul className="goat-list">
        {ids.map((id) => (
          <GoatCard key={id} id={id} name={names[id] || `Goat ${id}`} onRename={() => rename(id)} now={now} />
        ))}
      </ul>
    </>
  )
}

export default function App() {
  // undefined = still checking for a saved login, null = signed out
  const [user, setUser] = useState<User | null | undefined>(undefined)

  useEffect(() => onAuthStateChanged(auth, setUser), [])

  return (
    <>
      <header className="app-header">
        <img src={`${import.meta.env.BASE_URL}pwa-64x64.png`} alt="" width={40} height={40} />
        <h1>Goat Tracker</h1>
        {user && (
          <button className="sign-out" onClick={() => signOut(auth)}>
            Sign out
          </button>
        )}
      </header>

      <main>
        {user === undefined && <p className="meta">Loading…</p>}
        {user === null && <Login />}
        {user && <Dashboard user={user} />}
      </main>

      <PwaPrompt />
    </>
  )
}
