# Goat Tracker

React + TypeScript Progressive Web App (installable, works offline), built with Vite and `vite-plugin-pwa`.

Live: https://sitaramgit.github.io/goat-tracker/

## Development

```bash
npm install
npm run dev       # http://localhost:5173/goat-tracker/
npm run build     # type-check + production build into dist/
npm run preview   # serve the build locally (service worker active)
```

## App icon

Edit `public/favicon.svg`, then run `npm run generate-pwa-assets` to regenerate the PNG/ICO icons.

## Deployment

Every push to `main` builds and deploys to GitHub Pages via `.github/workflows/deploy.yml`.
One-time setup: repo **Settings → Pages → Source: GitHub Actions**.

The site base path is set in `vite.config.ts` (`/goat-tracker/`); change it if the repo is renamed.
