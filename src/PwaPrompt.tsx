import { useRegisterSW } from 'virtual:pwa-register/react'

export default function PwaPrompt() {
  const {
    offlineReady: [offlineReady, setOfflineReady],
    needRefresh: [needRefresh, setNeedRefresh],
    updateServiceWorker,
  } = useRegisterSW()

  if (!offlineReady && !needRefresh) return null

  const close = () => {
    setOfflineReady(false)
    setNeedRefresh(false)
  }

  return (
    <div className="toast" role="alert">
      <span>{needRefresh ? 'A new version is available.' : 'App ready to work offline.'}</span>
      {needRefresh && <button onClick={() => updateServiceWorker(true)}>Reload</button>}
      <button className="secondary" onClick={close}>Close</button>
    </div>
  )
}
