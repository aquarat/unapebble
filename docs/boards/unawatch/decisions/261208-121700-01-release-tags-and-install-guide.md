# Release tags named after the upstream version, and a guide for users

- Status: Accepted
- Date: 2026-12-08 12:17 UTC
- Decided by: maintainer (a GitHub release with the firmware per release tag,
  and an installation guide linked from the README); agent (the tag names,
  the tag check, the guide's form)

## Context
Both CIs already publish a release per `v*` tag (261126-130734-03,
261127-144548-02), but the port has made no such tag: the `v*` tags in the
repository are upstream's, on commits without these workflows. A plain
`v4.47.1` for the port could clash with upstream's own tag.

The release files are named with `git describe --tags`, which sees every tag.
The firmware takes its version from a plain `git describe`
(`tools/gitinfo.py`), which sees annotated tags only. A lightweight tag would
give a release whose firmware reports another version.

The install steps were in the board's page, among the developer's
documentation; a user who does not program asked for help installing it.

## Decision
- A release of the port is an annotated tag `v<upstream version>-una.<n>`,
  e.g. `v4.47.0-una.1`: the upstream release main is based on, and a number
  that counts up. `tools/gitinfo.py` accepts the form.
- Both workflows compare `git describe` with the name of a `v*` tag before
  building, and fail if they differ.
- `install.md` is the guide for users, in Markdown that GitHub and Sphinx both
  render, since the README links to it on GitHub. The release notes start
  with the link to the one file a user needs and to the guide, and say that
  the tether's `.ota` is not PebbleOS.

## Consequences
Making a release is tagging a commit and pushing the tag; when to do so is
the maintainer's choice. The guide says that installing the current firmware
through the bootloader is not confirmed on a watch yet: change it, and the
status table, once it is.
