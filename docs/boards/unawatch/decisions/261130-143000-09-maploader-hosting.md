# The map loader at unapebble.aquarat.co.uk, a Workers Static Assets site

- Status: Accepted
- Date: 2026-11-30 14:30 UTC
- Decided by: maintainer (the domain, Cloudflare Workers Static Assets as for the maintainer's
  other static apps, Forgejo CI deploying main); agent (details)

## Context
Web Bluetooth and WebUSB need a secure context: HTTPS or localhost. The map loader is a static
build. The repository is on Forgejo, push-mirrored to a public GitHub repository whose Actions are
off (261127-144548-03); Forgejo runs only `.forgejo/workflows`.

## Decision
- Worker `unapebble`, static assets only, custom domain `unapebble.aquarat.co.uk` attached by
  wrangler; workers.dev and preview URLs off. `tools/una/maploader/wrangler.jsonc` carries no
  account ID (the repository is public); CI passes it as `CLOUDFLARE_ACCOUNT_ID`.
- `.forgejo/workflows/maploader.yml` on `linux-arm64-docker` in a `node:24-bookworm` container,
  without JavaScript actions: every branch type-checks, tests, builds and dry-runs the deploy;
  `main` deploys when the Actions variable `DEPLOY_ENABLED` is `true`, with the repository secret
  `CLOUDFLARE_API_TOKEN` (a token for this project alone) and the variable
  `CLOUDFLARE_ACCOUNT_ID`, then checks the live page through 1.1.1.1.
- The firmware's WebUSB landing page is this address.
- The first deploy was by hand from the `maps` branch, so the maintainer can try the page before
  merging.

## Consequences
Phones and computers open the page in Chrome or Edge with no install. The page is public; it holds
no data of anyone's. Until the secret and variables are set, CI checks but does not deploy.
