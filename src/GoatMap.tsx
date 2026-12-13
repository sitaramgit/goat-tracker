import { useEffect, useMemo, useRef } from 'react'
import L from 'leaflet'
import { LayersControl, MapContainer, Marker, Polyline, Popup, TileLayer, useMap } from 'react-leaflet'
import 'leaflet/dist/leaflet.css'
import type { GoatLocation, HistoryPoint } from './firebase.ts'

export interface MapGoat {
  id: string
  name: string
  online: boolean
  location: GoatLocation
  trail: HistoryPoint[] // empty unless the goat's history is open
}

const DEFAULT_CENTER: L.LatLngTuple = [17.385, 78.4867] // used only until the first position arrives

const directionsUrl = (lat: number, lon: number) =>
  `https://www.google.com/maps/dir/?api=1&destination=${lat},${lon}`

function goatIcon(name: string, online: boolean, selected: boolean) {
  const label = name.replace(/[<>&"]/g, '') // names are user-typed; keep the HTML safe
  return L.divIcon({
    className: '',
    html: `<div class="goat-pin ${online ? 'online' : 'offline'}${selected ? ' selected' : ''}">
             <span class="goat-pin-dot">🐐</span><span class="goat-pin-label">${label}</span>
           </div>`,
    iconSize: [0, 0],
    iconAnchor: [16, 16],
    popupAnchor: [0, -14],
  })
}

// Zooms to fit all goats once, when the first positions arrive.
function FitOnFirstData({ points }: { points: L.LatLngTuple[] }) {
  const map = useMap()
  const done = useRef(false)
  useEffect(() => {
    if (done.current || points.length === 0) return
    done.current = true
    if (points.length === 1) map.setView(points[0], 17)
    else map.fitBounds(points, { padding: [40, 40], maxZoom: 17 })
  }, [map, points])
  return null
}

// Flies to the selected goat whenever the selection (or its position) changes.
function FlyToSelected({ target }: { target: L.LatLngTuple | null }) {
  const map = useMap()
  const lat = target?.[0]
  const lon = target?.[1]
  useEffect(() => {
    if (lat == null || lon == null) return
    map.flyTo([lat, lon], Math.max(map.getZoom(), 17), { duration: 0.8 })
  }, [map, lat, lon])
  return null
}

export default function GoatMap({
  goats,
  selectedId,
  onSelect,
  now,
}: {
  goats: MapGoat[]
  selectedId: string | null
  onSelect: (id: string) => void
  now: number
}) {
  const points = useMemo(() => goats.map((g) => [g.location.lat, g.location.lon] as L.LatLngTuple), [goats])
  const selected = goats.find((g) => g.id === selectedId)

  return (
    <MapContainer className="goat-map" center={DEFAULT_CENTER} zoom={13} scrollWheelZoom>
      <LayersControl position="topright">
        <LayersControl.BaseLayer checked name="Satellite">
          <TileLayer
            attribution="Tiles &copy; Esri"
            url="https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}"
            maxZoom={19}
          />
        </LayersControl.BaseLayer>
        <LayersControl.BaseLayer name="Street">
          <TileLayer
            attribution='&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a> contributors'
            url="https://tile.openstreetmap.org/{z}/{x}/{y}.png"
            maxZoom={19}
          />
        </LayersControl.BaseLayer>
      </LayersControl>

      <FitOnFirstData points={points} />
      <FlyToSelected target={selected ? [selected.location.lat, selected.location.lon] : null} />

      {goats.map((g) =>
        g.trail.length > 1 ? (
          <Polyline
            key={`trail-${g.id}`}
            positions={g.trail.map((p) => [p.lat, p.lon] as L.LatLngTuple)}
            pathOptions={{ color: '#ffd23f', weight: 3, opacity: 0.9, dashArray: '6 6' }}
          />
        ) : null,
      )}

      {goats.map((g) => (
        <Marker
          key={g.id}
          position={[g.location.lat, g.location.lon]}
          icon={goatIcon(g.name, g.online, g.id === selectedId)}
          eventHandlers={{ click: () => onSelect(g.id) }}
        >
          <Popup>
            <strong>{g.name}</strong>
            <br />
            {g.location.speed.toFixed(1)} km/h · updated {Math.round((now - g.location.updatedAt) / 60000)} min ago
            <br />
            <a href={directionsUrl(g.location.lat, g.location.lon)} target="_blank" rel="noreferrer">
              Navigate here
            </a>
          </Popup>
        </Marker>
      ))}
    </MapContainer>
  )
}
