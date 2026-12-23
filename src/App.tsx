import { useCallback, useEffect, useRef, useState } from 'react'
import { onAuthStateChanged, signOut, type User } from 'firebase/auth'
import { limitToLast, onValue, query, ref } from 'firebase/database'
import { auth, db, type GoatLocation, type GoatStatus, type HistoryPoint } from './firebase.ts'
import GoatMap, { type MapGoat } from './GoatMap.tsx'
import Login from './Login.tsx'
import PwaPrompt from './PwaPrompt.tsx'
import WaterPage from './WaterPage.tsx'
import './App.css'

const NAMES_KEY = 'goat-tracker:names'
const OFFLINE_AFTER_MS = 2 * 60 * 1000 // no packet for 2 minutes = offline
const TRAIL_POINTS = 100 // positions drawn as a trail on the map
const HISTORY_LIST = 10 // positions listed under the card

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

interface GoatData {
  status: GoatStatus | null
  location: GoatLocation | null
  history: HistoryPoint[] // oldest first; only loaded while History is open
}

const EMPTY: GoatData = { status: null, location: null, history: [] }

function GoatCard({
  id,
  name,
  data,
  update,
  now,
  showHistory,
  onToggleHistory,
  onShowOnMap,
  onRename,
}: {
  id: string
  name: string
  data: GoatData
  update: (id: string, patch: Partial<GoatData>) => void
  now: number
  showHistory: boolean
  onToggleHistory: () => void
  onShowOnMap: () => void
  onRename: () => void
}) {
  const { status, location, history } = data

  useEffect(() => {
    const offStatus = onValue(ref(db, `goats/${id}/status`), (s) => update(id, { status: s.val() }))
    const offLocation = onValue(ref(db, `goats/${id}/location`), (s) => update(id, { location: s.val() }))
    return () => {
      offStatus()
      offLocation()
    }
  }, [id, update])

  useEffect(() => {
    if (!showHistory) return
    const off = onValue(query(ref(db, `goats/${id}/history`), limitToLast(TRAIL_POINTS)), (s) => {
      update(id, { history: Object.values((s.val() ?? {}) as Record<string, HistoryPoint>) })
    })
    return () => {
      off()
      update(id, { history: [] })
    }
  }, [id, showHistory, update])

  const online = status != null && now - status.lastSeen < OFFLINE_AFTER_MS
  const recent = history.slice(-HISTORY_LIST).reverse() // newest first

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
          <button onClick={onShowOnMap}>Show on map</button>
        </div>
      ) : (
        <p className="meta">No GPS position received yet.</p>
      )}

      <div className="card-actions">
        <button className="secondary" onClick={onToggleHistory}>
          {showHistory ? 'Hide trail' : 'Trail'}
        </button>
        <button className="secondary" onClick={onRename}>
          Rename
        </button>
      </div>

      {showHistory && (
        <ol className="history">
          {recent.length === 0 && <li>No history yet.</li>}
          {recent.map((p) => (
            <li key={p.gpsTime}>
              {new Date(p.gpsTime).toLocaleTimeString()} · {p.lat.toFixed(5)}, {p.lon.toFixed(5)} ·{' '}
              {p.speed.toFixed(1)} km/h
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
  const [data, setData] = useState<Record<string, GoatData>>({})
  const [selectedId, setSelectedId] = useState<string | null>(null)
  const [trailIds, setTrailIds] = useState<Set<string>>(new Set())
  const [error, setError] = useState<string | null>(null)
  const [loading, setLoading] = useState(true)
  const mapRef = useRef<HTMLDivElement>(null)
  const now = useNow(10_000)

  const update = useCallback((id: string, patch: Partial<GoatData>) => {
    setData((d) => ({ ...d, [id]: { ...(d[id] ?? EMPTY), ...patch } }))
  }, [])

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

  const nameOf = (id: string) => names[id] || `Goat ${id}`

  const rename = (id: string) => {
    const next = window.prompt(`Name for goat ${id}`, names[id] ?? '')
    if (next === null) return
    setNames((n) => ({ ...n, [id]: next.trim() }))
  }

  const toggleTrail = (id: string) =>
    setTrailIds((s) => {
      const next = new Set(s)
      if (next.has(id)) next.delete(id)
      else next.add(id)
      return next
    })

  const showOnMap = (id: string) => {
    setSelectedId(id)
    mapRef.current?.scrollIntoView({ behavior: 'smooth', block: 'start' })
  }

  const mapGoats: MapGoat[] = ids.flatMap((id) => {
    const d = data[id]
    if (!d?.location) return []
    const online = d.status != null && now - d.status.lastSeen < OFFLINE_AFTER_MS
    return [{ id, name: nameOf(id), online, location: d.location, trail: d.history }]
  })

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

      <div ref={mapRef} className="map-wrap">
        <GoatMap goats={mapGoats} selectedId={selectedId} onSelect={setSelectedId} now={now} />
      </div>

      <ul className="goat-list">
        {ids.map((id) => (
          <GoatCard
            key={id}
            id={id}
            name={nameOf(id)}
            data={data[id] ?? EMPTY}
            update={update}
            now={now}
            showHistory={trailIds.has(id)}
            onToggleHistory={() => toggleTrail(id)}
            onShowOnMap={() => showOnMap(id)}
            onRename={() => rename(id)}
          />
        ))}
      </ul>
    </>
  )
}

type Page = 'goats' | 'water'
const pageFromHash = (): Page => (window.location.hash === '#/water' ? 'water' : 'goats')

export default function App() {
  // undefined = still checking for a saved login, null = signed out
  const [user, setUser] = useState<User | null | undefined>(undefined)
  const [page, setPage] = useState<Page>(pageFromHash)

  useEffect(() => onAuthStateChanged(auth, setUser), [])
  useEffect(() => {
    const onHash = () => setPage(pageFromHash())
    window.addEventListener('hashchange', onHash)
    return () => window.removeEventListener('hashchange', onHash)
  }, [])

  return (
    <>
      <header className="app-header">
        <img src={`${import.meta.env.BASE_URL}pwa-64x64.png`} alt="" width={40} height={40} />
        <h1>{page === 'water' ? 'Water Monitor' : 'Goat Tracker'}</h1>
        {user && (
          <button className="sign-out" onClick={() => signOut(auth)}>
            Sign out
          </button>
        )}
      </header>

      {user && (
        <nav className="tabs">
          <a href="#/" className={page === 'goats' ? 'active' : ''}>
            Goats
          </a>
          <a href="#/water" className={page === 'water' ? 'active' : ''}>
            Water (TDS)
          </a>
        </nav>
      )}

      <main>
        {user === undefined && <p className="meta">Loading…</p>}
        {user === null && <Login />}
        {user && (page === 'water' ? <WaterPage /> : <Dashboard user={user} />)}
      </main>

      <PwaPrompt />
    </>
  )
}
