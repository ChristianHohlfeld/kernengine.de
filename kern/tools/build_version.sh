#!/usr/bin/env bash
# Which Kern this is, for people and for programs: "<commit> <version> <date>". The version is a whole number that
# grows by one with every merge to main (the commits of main's own line), so of two builds the newer one has the higher
# number; the commit says exactly which. The CI writes it into editor/build.json and into kern_robotd: the Studio's
# Roboter panel compares the two.
#   kern/tools/build_version.sh
# Without the whole history (a shallow clone) there is no number: "<commit> 0 <date>". Not a commit (no repository,
# or files changed since): "- 0 -".
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
if ! sha="$(git rev-parse HEAD 2>/dev/null)" || ! git diff --quiet HEAD -- .. 2>/dev/null; then echo "- 0 -"; exit 0; fi
version=0
if [ "$(git rev-parse --is-shallow-repository)" = false ]; then version="$(git rev-list --count --first-parent HEAD)"; fi
echo "$sha $version $(TZ=Europe/Berlin git show -s --date=format-local:%Y-%m-%d --format=%cd HEAD)"
