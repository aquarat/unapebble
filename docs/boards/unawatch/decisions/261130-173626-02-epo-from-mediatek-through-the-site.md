# Orbit predictions from MediaTek's public EPO file, through the site's Worker

- Status: Accepted
- Date: 2026-11-30 17:36 UTC
- Decided by: agent; the owner accepted redistributing MediaTek's file (2026-11-30)

## Context
The receiver takes Airoha's EPO records (261130-173626-01). UNA's kernel has no
server address; its phone app fetches the files. Checked on 2026-11-30:

- `https://epodownload.mediatek.com/EPO.DAT`, long used openly by GPS tools and
  phone configurations: 200, no credentials, 276,480 bytes, 120 sets of the 32
  GPS satellites (30 days from today's 00:00 GPS), rewritten that morning, with
  `EPO.MD5` beside it. No CORS headers. Every other file name there (GPS and
  GLONASS, Galileo, BeiDou, quick EPO) answers 403.
- Airoha's server (`elpo.airoha.com`), with the multi-constellation files,
  needs a vendor, project and device ID that module makers hand out to their
  customers, 20 downloads a device a day. The IDs some vendors have published
  are theirs, not ours to use.
- No licence or terms for the MediaTek server were found; MediaTek's website
  terms speak of personal, non-commercial use of the website. This project is
  non-commercial and fetches one file a few times a day.
- Open data: broadcast ephemeris (BKG's daily RINEX navigation files, no login)
  could not be used: no public PAIR command injects ephemeris, and the EPO
  record layout is not published (one paper decoded it in part).

## Decision
- The site's Worker answers `/epo/EPO.DAT` and nothing else under `/epo/`: it
  fetches MediaTek's `EPO.DAT` and `EPO.MD5`, checks the size (at most
  512 KiB), the MD5 and the records' layout, and keeps the file in the edge
  cache for 6 hours (browsers 1 hour). Nothing from the request reaches the
  upstream: one fixed URL, so it is no open proxy. A failure is a 502 and is
  not cached. The rest of the site stays static assets; the Worker runs first
  only for `/epo/*`.
- The page fetches it, checks it again, and sends the watch the days chosen.
- The owner accepted the unclear terms (2026-11-30), and the Worker was
  deployed that day, ahead of the watch tests: the one new path is harmless
  on its own, and the page's section fails cleanly on firmware without it.

## Consequences
GPS only. If MediaTek closes the file, the page says the data could not be
fetched and the watch runs unassisted, as before; the alternative is to ask
Airoha or a module maker for credentials. Predictions degrade with age, so the
page sends 7 days by default and the watch shows how many remain.
