import { useEffect, useState, type FormEvent } from 'react'
import PwaPrompt from './PwaPrompt.tsx'
import './App.css'

interface Goat {
  id: string
  name: string
  addedAt: string
}

const STORAGE_KEY = 'goat-tracker:goats'

function loadGoats(): Goat[] {
  try {
    return JSON.parse(localStorage.getItem(STORAGE_KEY) ?? '[]') as Goat[]
  } catch {
    return []
  }
}

export default function App() {
  const [goats, setGoats] = useState<Goat[]>(loadGoats)
  const [name, setName] = useState('')

  useEffect(() => {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(goats))
  }, [goats])

  const addGoat = (e: FormEvent) => {
    e.preventDefault()
    const trimmed = name.trim()
    if (!trimmed) return
    setGoats((g) => [{ id: crypto.randomUUID(), name: trimmed, addedAt: new Date().toISOString() }, ...g])
    setName('')
  }

  const removeGoat = (id: string) => setGoats((g) => g.filter((goat) => goat.id !== id))

  return (
    <>
      <header className="app-header">
        <img src={`${import.meta.env.BASE_URL}pwa-64x64.png`} alt="" width={40} height={40} />
        <h1>Goat Tracker</h1>
      </header>

      <main>
        <form className="add-form" onSubmit={addGoat}>
          <input
            value={name}
            onChange={(e) => setName(e.target.value)}
            placeholder="Goat name or tag"
            aria-label="Goat name or tag"
          />
          <button type="submit">Add</button>
        </form>

        <p className="count">{goats.length} goat{goats.length === 1 ? '' : 's'}</p>

        <ul className="goat-list">
          {goats.map((goat) => (
            <li key={goat.id}>
              <div>
                <strong>{goat.name}</strong>
                <small>Added {new Date(goat.addedAt).toLocaleDateString()}</small>
              </div>
              <button className="secondary" onClick={() => removeGoat(goat.id)} aria-label={`Remove ${goat.name}`}>
                Remove
              </button>
            </li>
          ))}
        </ul>
      </main>

      <PwaPrompt />
    </>
  )
}
