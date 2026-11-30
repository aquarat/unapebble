# Firmware on GitHub for every commit

- Status: Accepted
- Date: 2026-11-30 17:17 UTC
- Decided by: maintainer (firmware on GitHub for every commit, for users to
  install); agent (artifacts, retention, the download links)

## Context
`.github/workflows/unawatch.yml` built main and pull requests into main and
kept the build for 14 days (261127-144548-02). Only the latest main and `v*`
tags reached users, as releases. GitHub requires signing in to download a
workflow artifact, even from a public repository (the API answers 401 and
the web link 404 without a session), and shows a run's step summary and
logs to signed-in viewers only. Listing runs and artifacts needs no login,
and a run's page shows each artifact's `sha256:` digest to anyone.

Ways to download without a login that were weighed:

- **A release per commit:** a release needs a tag, and the push mirror
  (`git push --mirror`) deletes any tag made on GitHub, turning its release
  into a draft (261127-144548-02). Tags made on Forgejo for each commit
  would fill the tag list. Not possible as things are.
- **The rolling `unawatch-latest` release:** already login-free, but main
  only and one commit at a time.
- **nightly.link** (open source, AGPL, run by one developer with no
  affiliation to GitHub; no terms of service; keeps access logs up to three
  months): it redirects to the time-limited download link GitHub gives it,
  for public repositories without installing anything, and lists the latest
  successful build of a branch at
  `nightly.link/<owner>/<repo>/workflows/<workflow>/<branch>`. It sits in
  the download path, so a compromised service could hand out another file;
  the digest on GitHub's run page catches that. Tested on this repository:
  the `.zip` it served matched the digest.
- **A builds page on the map loader's site** listing recent runs from the
  public API: it can show the builds, but its links would still need a
  login, unless they go through nightly.link or a Worker holding a token.

## Decision
- Every pushed branch and pull request builds. Each run keeps two artifacts
  for 90 days, the maximum for a public repository: `unapebble_unawatch_<git
  describe>`, the `.ota` and its `SHA256SUMS`, and `..._debug`, everything a
  release carries (the `.ota`, ELF, HEX, tether stub; a release build has no
  log dictionary).
  Pushed commits are not cancelled by a newer push; pull request runs are.
- The run's summary, for signed-in viewers, shows the commit, branch,
  version, the `.ota`'s and the `.zip`'s SHA-256, the install steps, the
  artifact's link and its nightly.link link.
- For people without a GitHub account, the README and the board's
  documentation point at nightly.link's page of a branch's latest build,
  with how to check the `.zip` against the digest on GitHub's run page.
- Releases, the compiler cache and the security rules (pinned actions,
  read-only token for builds, no `pull_request_target`) are unchanged; the
  release job takes the debug artifact.
- Upstream's `build-firmware.yml` is left as it is: its artifacts already
  get the repository's default of 90 days.

## Consequences
Users download any commit's firmware from the run's summary. nightly.link is
a third party, free and without guarantees; it may throttle, since it shares
its own rate limit when its GitHub App is not installed. Installing that app
(read-only access to Actions) is a repository setting left to the
maintainer. A builds page on `unapebble.aquarat.co.uk`, listing the runs
from the public API with the same links, is proposed for the map loader's
branch, which owns that site. Artifact storage is free for public
repositories.
