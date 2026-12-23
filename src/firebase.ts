import { initializeApp } from 'firebase/app'
import { getAuth } from 'firebase/auth'
import { getDatabase } from 'firebase/database'

// Firebase web config. These values are not secrets: they end up in the
// browser bundle anyway. Access is controlled by Firebase Authentication and
// the Realtime Database rules (see firebase-rules.json).
const firebaseConfig = {
  apiKey: 'AIzaSyAyeH-s3gfuybgAIVFWw7lNVNs6s-i-O0o',
  authDomain: 'goat-tracker-8cd06.firebaseapp.com',
  databaseURL: 'https://goat-tracker-8cd06-default-rtdb.firebaseio.com',
  projectId: 'goat-tracker-8cd06',
  storageBucket: 'goat-tracker-8cd06.firebasestorage.app',
  messagingSenderId: '536341421102',
  appId: '1:536341421102:web:f2caceeba3c48d25edd3bf',
  measurementId: 'G-PDXSRZFLXL',
}

export const app = initializeApp(firebaseConfig)
export const db = getDatabase(app)
export const auth = getAuth(app)

// Shape of /goats/<id>, as written by the ESP32 receiver.
export interface GoatStatus {
  seq: number
  fix: number
  sats: number
  hdop: number
  rssi: number
  snr: number
  uptime: number
  lastSeen: number // server timestamp, ms
}

export interface GoatLocation {
  lat: number
  lon: number
  alt: number
  speed: number
  course: number
  gpsTime: string
  updatedAt: number // server timestamp, ms
}

export interface HistoryPoint {
  lat: number
  lon: number
  speed: number
  gpsTime: string
  t: number
}

export interface GoatRecord {
  status?: GoatStatus
  location?: GoatLocation
  history?: Record<string, HistoryPoint>
}

// Shape of /water_monitoring/latest/<deviceId>, as written by the TDS monitor.
export interface WaterReading {
  tds: number // ppm; -1 = no valid reading
  raw_mv: number
  temp_c: number
  temp_source: string
  status: 'ok' | 'dry' | 'sensor_fault'
  wifi_status: boolean
  rssi: number
  fw: string
  mac?: string
  uptime_s: number
  pending?: number // readings stored on the device, not yet sent
  last_updated: number // server timestamp, ms
}

// /water_monitoring/history/<deviceId>/<YYYY-MM-DD>/<HHMM>
export interface WaterHistoryPoint {
  tds: number
  t: number // ms; time the reading was taken (device clock, NTP)
  s?: 'ok' | 'dry'
}
