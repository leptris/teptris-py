#!/usr/bin/env bash
# Build the sdist: the engine source is vendored from the SSOT pin and
# the sdist compiles it at pip-install time (setup.py's vendored mode)
# on any platform with a C compiler.
#
# The engine pin comes from leptris-runtime.toml — via the plan's
# ENGINE_REPO/ENGINE_VERSION/ENGINE_TAG env in the shared release
# workflow, or read from the SSOT here for a local run.
set -euo pipefail
cd "$(dirname "$0")/.."

ssot_top() {
  sed -n "s/^$1[[:space:]]*=[[:space:]]*\"\([^\"]*\)\".*/\1/p" leptris-runtime.toml | head -1
}

ENGINE_REPO="${ENGINE_REPO:-$(ssot_top engine_repo)}"
ENGINE_VERSION="${ENGINE_VERSION:-$(ssot_top engine_version)}"
ENGINE_TAG="${ENGINE_TAG:-v${ENGINE_VERSION}}"
[ -n "${ENGINE_REPO}" ] && [ -n "${ENGINE_VERSION}" ] || {
  echo "make-sdist: no engine pin (set ENGINE_REPO/ENGINE_VERSION or add leptris-runtime.toml)" >&2
  exit 1
}
echo "sdist rides ${ENGINE_REPO} ${ENGINE_TAG}" >&2

rm -rf vendor .sdist-tmp
mkdir -p vendor
trap 'rm -rf .sdist-tmp vendor' EXIT
git clone -q --depth 1 --branch "${ENGINE_TAG}" \
  "https://github.com/${ENGINE_REPO}.git" .sdist-tmp >&2
mkdir -p vendor/libteptris
cp -R .sdist-tmp/src vendor/libteptris/src
cp .sdist-tmp/LICENSE.md vendor/libteptris/LICENSE.md
python3 -m pip install --quiet --upgrade build
python3 -m build --sdist
