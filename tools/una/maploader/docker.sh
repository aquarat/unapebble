#!/bin/sh
# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs a command in the maploader's Node container, with the repository
# mounted at /work and this directory as the working directory:
#
#   tools/una/maploader/docker.sh npm ci
#   tools/una/maploader/docker.sh npm test
#   tools/una/maploader/docker.sh node cli-dist/cli.js stats ../../../build-maps/zurich.umap
#
# Nothing is installed on the host. SELinux (Fedora) allows the mount with
# label=disable, without relabelling the tree. DOCKER overrides the docker command
# (default "sudo -n docker", as the user is not in the docker group).

set -eu

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
image=${MAPLOADER_IMAGE:-node:24-bookworm@sha256:6449e19d8184d84062525b6a7524def03146c2cb04a7f08b076680d0e8e4240a}
docker=${DOCKER:-sudo -n docker}

tty=
if [ -t 0 ] && [ -t 1 ]; then
  tty=-it
fi

# shellcheck disable=SC2086
exec $docker run --rm $tty --cgroup-parent=batch.slice --security-opt label=disable \
  -u "$(id -u):$(id -g)" -e HOME=/tmp -e npm_config_cache=/tmp/.npm \
  ${MAPLOADER_PORTS:-} \
  -v "$repo:/work" -w /work/tools/una/maploader \
  "$image" "$@"
