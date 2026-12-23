import { useEffect, useMemo, useRef, useState, type PointerEvent } from 'react'
import { onValue, ref, set } from 'firebase/database'
import { db, type WaterHistoryPoint, type WaterReading } from './firebase.ts'

const OFFLINE_AFTER_MS = 12 * 60 * 1000 // device uploads every 5 min; 2 missed = offline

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

// tds_a1b2c3d4e5f6 -> "TDS D4E5F6" (matches the device's OLED / hotspot name)
function defaultName(id: string): string {
  const m = id.match(/^tds_([0-9a-f]{12})$/)
  if (m) return `TDS ${m[1].slice(6).toUpperCase()}`
  const s = id.replace(/_/g, ' ')
  return s.charAt(0).toUpperCase() + s.slice(1)
}

function localDate(d: Date): string {
  const p = (n: number) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())}`
}

// Drinking-water guide (BIS IS 10500: 500 ppm acceptable limit).
type Level = 'good' | 'warning' | 'serious' | 'critical'
function quality(tds: number): { label: string; level: Level } {
  if (tds < 50) return { label: 'Very low (RO water)', level: 'good' }
  if (tds <= 300) return { label: 'Excellent', level: 'good' }
  if (tds <= 500) return { label: 'Good', level: 'good' }
  if (tds <= 900) return { label: 'Fair: above limit', level: 'warning' }
  if (tds <= 1200) return { label: 'Poor', level: 'serious' }
  return { label: 'Not drinkable', level: 'critical' }
}

function Reading({ r }: { r: WaterReading }) {
  if (r.status === 'dry') return <p className="tds-note">Probe not in water</p>
  if (r.status === 'sensor_fault' || r.tds < 0) return <p className="tds-note">Sensor fault: check the probe wiring</p>
  const q = quality(r.tds)
  return (
    <div className="tds-reading">
      <span className="tds-value">
        {Math.round(r.tds)}
        <small> ppm</small>
      </span>
      <span className={`level level-${q.level}`}>{q.label}</span>
    </div>
  )
}

// ---------------------------------------------------------------------
//  Day chart: one series (TDS over the day), crosshair tooltip, table view
// ---------------------------------------------------------------------
const W = 600
const H = 200
const PAD = { top: 12, right: 12, bottom: 24, left: 40 }

function niceMax(v: number): number {
  if (v <= 0) return 100
  const step = 10 ** Math.floor(Math.log10(v))
  return Math.ceil((v * 1.1) / step) * step
}

function DayChart({ points, day }: { points: WaterHistoryPoint[]; day: string }) {
  const [hover, setHover] = useState<number | null>(null)
  const svgRef = useRef<SVGSVGElement>(null)
  const start = new Date(`${day}T00:00:00`).getTime()
  const end = start + 24 * 3600 * 1000
  const yMax = niceMax(Math.max(...points.map((p) => p.tds), 0))
  const x = (t: number) => PAD.left + ((t - start) / (end - start)) * (W - PAD.left - PAD.right)
  const y = (v: number) => H - PAD.bottom - (v / yMax) * (H - PAD.top - PAD.bottom)
  const path = points.map((p, i) => `${i ? 'L' : 'M'}${x(p.t).toFixed(1)},${y(p.tds).toFixed(1)}`).join('')
  const yTicks = [0, yMax / 2, yMax]
  const hours = [0, 6, 12, 18, 24]

  const onMove = (e: PointerEvent<SVGSVGElement>) => {
    const box = svgRef.current?.getBoundingClientRect()
    if (!box || points.length === 0) return
    const px = ((e.clientX - box.left) / box.width) * W
    let best = 0
    points.forEach((p, i) => {
      if (Math.abs(x(p.t) - px) < Math.abs(x(points[best].t) - px)) best = i
    })
    setHover(best)
  }

  const h = hover != null ? points[hover] : null
  return (
    <div className="chart">
      <svg
        ref={svgRef}
        viewBox={`0 0 ${W} ${H}`}
        role="img"
        aria-label={`TDS through ${day}, ${points.length} readings`}
        onPointerMove={onMove}
        onPointerLeave={() => setHover(null)}
      >
        {yTicks.map((v) => (
          <g key={v}>
            <line className="grid" x1={PAD.left} x2={W - PAD.right} y1={y(v)} y2={y(v)} />
            <text className="axis" x={PAD.left - 6} y={y(v) + 4} textAnchor="end">
              {Math.round(v)}
            </text>
          </g>
        ))}
        {hours.map((hr) => (
          <text key={hr} className="axis" x={x(start + hr * 3600e3)} y={H - 6} textAnchor="middle">
            {String(hr).padStart(2, '0')}:00
          </text>
        ))}
        <path className="line" d={path} />
        {points.length === 1 && <circle className="dot" cx={x(points[0].t)} cy={y(points[0].tds)} r={4} />}
        {h && (
          <g>
            <line className="crosshair" x1={x(h.t)} x2={x(h.t)} y1={PAD.top} y2={H - PAD.bottom} />
            <circle className="dot" cx={x(h.t)} cy={y(h.tds)} r={5} />
          </g>
        )}
      </svg>
      {h && (
        <div className="chart-tip" style={{ left: `${(x(h.t) / W) * 100}%` }}>
          <strong>{Math.round(h.tds)} ppm</strong>
          <span>{new Date(h.t).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })}</span>
        </div>
      )}
    </div>
  )
}

function HistoryPanel({ id }: { id: string }) {
  const [today] = useState(() => localDate(new Date()))
  const [day, setDay] = useState(today)
  const [loaded, setLoaded] = useState<{ day: string; points: WaterHistoryPoint[] } | null>(null)
  const [asTable, setAsTable] = useState(false)
  const points = loaded?.day === day ? loaded.points : null // null while the new day loads

  useEffect(
    () =>
      onValue(ref(db, `water_monitoring/history/${id}/${day}`), (s) => {
        const v = (s.val() ?? {}) as Record<string, WaterHistoryPoint>
        const list = Object.values(v)
          .filter((p) => typeof p.t === 'number' && p.tds >= 0 && p.s !== 'dry') // dry probe: not a water reading
          .sort((a, b) => a.t - b.t)
        setLoaded({ day, points: list })
      }),
    [id, day],
  )

  const stats = useMemo(() => {
    if (!points?.length) return null
    const v = points.map((p) => p.tds)
    return { min: Math.min(...v), max: Math.max(...v), avg: v.reduce((a, b) => a + b, 0) / v.length }
  }, [points])

  return (
    <div className="water-history">
      <div className="history-bar">
        <input type="date" value={day} max={today} onChange={(e) => e.target.value && setDay(e.target.value)} aria-label="Day" />
        <button className="secondary" onClick={() => setAsTable((t) => !t)}>
          {asTable ? 'Chart' : 'Table'}
        </button>
      </div>
      {points === null && <p className="meta">Loading…</p>}
      {points?.length === 0 && <p className="meta">No readings on this day.</p>}
      {stats && (
        <p className="meta">
          Min {Math.round(stats.min)} · Avg {Math.round(stats.avg)} · Max {Math.round(stats.max)} ppm · {points!.length} readings
        </p>
      )}
      {points && points.length > 0 &&
        (asTable ? (
          <div className="water-table-wrap">
          <table className="water-table">
            <thead>
              <tr>
                <th>Time</th>
                <th>TDS (ppm)</th>
              </tr>
            </thead>
            <tbody>
              {[...points].reverse().map((p) => (
                <tr key={p.t}>
                  <td>{new Date(p.t).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })}</td>
                  <td>{Math.round(p.tds)}</td>
                </tr>
              ))}
            </tbody>
          </table>
          </div>
        ) : (
          <DayChart points={points} day={day} />
        ))}
    </div>
  )
}

function DeviceCard({ id, name, r, now }: { id: string; name?: string; r: WaterReading; now: number }) {
  const [open, setOpen] = useState(false)
  const online = now - r.last_updated < OFFLINE_AFTER_MS
  const rename = () => {
    const next = window.prompt(`Name for ${defaultName(id)} (e.g. house or owner)`, name ?? '')
    if (next === null) return
    set(ref(db, `water_monitoring/names/${id}`), next.trim() || null).catch((e: unknown) =>
      window.alert(`Could not save the name: ${e instanceof Error ? e.message : String(e)}`),
    )
  }
  return (
    <li className="goat-card">
      <div className="goat-card-head">
        <div>
          <strong>{name || defaultName(id)}</strong>
          <small>
            ID {id}
            {r.mac ? ` · MAC ${r.mac}` : ''}
          </small>
        </div>
        <span className={`badge ${online ? 'online' : 'offline'}`}>{online ? 'Online' : 'Offline'}</span>
      </div>
      <Reading r={r} />
      <p className="meta">
        Updated {timeAgo(r.last_updated, now)} · Wi-Fi {r.rssi} dBm · {r.temp_c} °C ({r.temp_source}) · FW {r.fw}
      </p>
      {(r.pending ?? 0) > 1 && (
        <p className="meta">{r.pending} stored readings still being sent from the device…</p>
      )}
      <div className="card-actions">
        <button className="secondary" onClick={() => setOpen((o) => !o)}>
          {open ? 'Hide history' : 'History'}
        </button>
        <button className="secondary" onClick={rename}>
          Rename
        </button>
      </div>
      {open && <HistoryPanel id={id} />}
    </li>
  )
}

export default function WaterPage() {
  const [latest, setLatest] = useState<Record<string, WaterReading> | null>(null)
  const [names, setNames] = useState<Record<string, string>>({})
  const [error, setError] = useState<string | null>(null)
  const now = useNow(10_000)

  useEffect(() => onValue(ref(db, 'water_monitoring/names'), (s) => setNames((s.val() ?? {}) as Record<string, string>)), [])

  useEffect(
    () =>
      onValue(
        ref(db, 'water_monitoring/latest'),
        (s) => {
          setLatest((s.val() ?? {}) as Record<string, WaterReading>)
          setError(null)
        },
        (e) => setError(e.message),
      ),
    [],
  )

  const ids = Object.keys(latest ?? {}).sort((a, b) => a.localeCompare(b, undefined, { numeric: true }))

  return (
    <>
      <div className="toolbar">
        <p className="count">
          {latest === null ? 'Loading…' : `${ids.length} water monitor${ids.length === 1 ? '' : 's'}`}
        </p>
      </div>
      {error && <p className="error">Could not load water data: {error}</p>}
      {latest !== null && !error && ids.length === 0 && (
        <p className="meta">No readings yet. They appear here after a TDS monitor's first upload (about 30 s after it joins Wi-Fi).</p>
      )}
      <ul className="goat-list">
        {ids.map((id) => (
          <DeviceCard key={id} id={id} name={names[id]} r={latest![id]} now={now} />
        ))}
      </ul>
    </>
  )
}
