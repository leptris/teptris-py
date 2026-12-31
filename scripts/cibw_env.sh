#!/usr/bin/env bash
# cibw_env.sh — the teptris-py cibuildwheel cell recipe
# (docs/runtime-native-release.md §3.1 in leptris/.github).
#
# The shared python-wheel-release workflow runs this hook on the cell's
# runner before cibuildwheel, with CELL_PLATFORM, CELL_OS, CELL_ARCH,
# ENGINE_REPO, ENGINE_VERSION, ENGINE_TAG, PACKAGE_VERSION and
# PLAN_CIBW_ENVIRONMENT in the environment. ONLY CIBW_* KEY=VALUE lines
# go to stdout; every diagnostic and build log goes to stderr.
#
# The workflow owns CIBW_BUILD, CIBW_ARCHS_*, CIBW_CONTAINER_ENGINE and
# the CIBW_MANYLINUX_*_IMAGE / CIBW_MUSLLINUX_*_IMAGE pins (it rejects
# them if emitted here); everything below is the repo's own build
# recipe: fetch the engine at the SSOT pin, build its static archive
# (runner-side on macOS/Windows, inside each Linux container), stage
# the engine source into the wheel, and round-trip the installed wheel.
set -euo pipefail
cd "$(dirname "$0")/.."

CELL_PLATFORM="${CELL_PLATFORM:?CELL_PLATFORM is required}"
CELL_OS="${CELL_OS:-$(uname -s)}"

ssot_top() {
  sed -n "s/^$1[[:space:]]*=[[:space:]]*\"\([^\"]*\)\".*/\1/p" leptris-runtime.toml | head -1
}
ENGINE_REPO="${ENGINE_REPO:-$(ssot_top engine_repo)}"
ENGINE_VERSION="${ENGINE_VERSION:-$(ssot_top engine_version)}"
ENGINE_TAG="${ENGINE_TAG:-v${ENGINE_VERSION}}"
[ -n "${ENGINE_REPO}" ] && [ -n "${ENGINE_VERSION}" ] || {
  echo "cibw_env: no engine pin (upstream env or leptris-runtime.toml)" >&2
  exit 1
}

# 1. The engine source at the SSOT pin. The shared workflow checks out
#    only the binding; the engine repo lives here.
if [ ! -f libteptris-src/src/include/teptris/teptris.h ]; then
  echo "cibw_env: fetching ${ENGINE_REPO} ${ENGINE_TAG}" >&2
  rm -rf libteptris-src
  git clone -q --depth 1 --branch "${ENGINE_TAG}" \
    "https://github.com/${ENGINE_REPO}.git" libteptris-src >&2
fi

# 2. The static archive. Linux cells build INSIDE each container (below)
#    so the archive links the container libc (glibc/musl) it ships
#    with; macOS and Windows build on the runner, PGO-trained where it
#    pays (ci-lib-build.sh).
case "${CELL_OS}" in
  Linux) ;;
  macOS)
    TEPTRIS_MACOS_UNIVERSAL=1 bash scripts/ci-lib-build.sh >&2
    ;;
  Windows)
    if [ "${CELL_PLATFORM}" = "win32" ]; then
      TEPTRIS_MSVC_ARCH=x86 bash scripts/ci-lib-build.sh >&2
    else
      bash scripts/ci-lib-build.sh >&2
    fi
    ;;
  *)
    echo "cibw_env: unsupported CELL_OS ${CELL_OS}" >&2
    exit 1
    ;;
esac

# 3. The wheel carries the engine source tree beside the compiled
#    extension (packaging doctrine); the test runs from a directory that
#    is not the checkout, so the smoke script is copied into it.
echo "CIBW_BEFORE_BUILD=rm -rf src/teptris/_engine && cp -r libteptris-src/src src/teptris/_engine && cp -r libteptris-src/src src/teptris/_engine/src && cp libteptris-src/LICENSE.md src/teptris/_engine/LICENSE.md"
echo "CIBW_TEST_SOURCES=scripts/runtime_smoke.py"
echo "CIBW_TEST_COMMAND=python scripts/runtime_smoke.py"

if [ "${CELL_OS}" = "Linux" ]; then
  if [ "${CELL_PLATFORM}" = "manylinux2014_i686" ]; then
    # The 32-bit manylinux2014 container cannot reach PyPI (teptris-py
    # #168): no pip-installed cmake/ninja, no isolated build env. The
    # engine compiles with the container's cc, the runner downloads the
    # setuptools/wheel wheels the container installs offline, the build
    # frontend runs without isolation, and cibuildwheel's venv test
    # (which pip-installs virtualenv) is skipped.
    python3 -m pip download -q --no-deps setuptools wheel -d vendored-wheels >&2
    echo "CIBW_BUILD_FRONTEND=build; args: -n"
    echo "CIBW_TEST_SKIP=*"
    echo "CIBW_ENVIRONMENT=TEPTRIS_INCLUDE=libteptris-src/src/include TEPTRIS_LIBDIR=libteptris-src/build/src TEPTRIS_LINUX_DIRECT=1"
    echo "CIBW_BEFORE_ALL_LINUX=set -eux; rm -rf /tmp/teptris-obj; mkdir -p libteptris-src/build/src /tmp/teptris-obj; rm -f libteptris-src/build/src/libteptris.a; n=0; for f in \$(find libteptris-src/src/teptris -name '*.c'); do n=\$((n+1)); cc -O2 -fPIC -std=c99 -I libteptris-src/src/include -I libteptris-src/src -c \"\$f\" -o \"/tmp/teptris-obj/\$n.o\"; done; ar rcs libteptris-src/build/src/libteptris.a /tmp/teptris-obj/*.o; rm -rf /tmp/teptris-obj; for v in 310 311 312 313 314; do /opt/python/cp\$v-cp\$v/bin/python -m pip install -q --no-index --no-deps vendored-wheels/*.whl; done"
  else
    # Every other Linux cell has PyPI inside the container: PGO+LTO via
    # the C core's build-pgo.sh (musllinux adds build-base first).
    echo "CIBW_ENVIRONMENT=TEPTRIS_INCLUDE=libteptris-src/src/include TEPTRIS_LIBDIR=libteptris-src/build/src TEPTRIS_LINUX_DIRECT=0"
    echo "CIBW_BEFORE_ALL_LINUX=set -eux; if command -v apk >/dev/null 2>&1; then apk add --no-cache build-base bash; fi; python3 -m pip install -q cmake ninja; python3 libteptris-src/scripts/gen_bench_corpus.py libteptris-src/bench-corpus; TEPTRIS_PGO_LTO=1 bash libteptris-src/scripts/build-pgo.sh libteptris-src libteptris-src/build libteptris-src/bench-corpus"
  fi

elif [ "${CELL_OS}" = "macOS" ]; then
  echo "CIBW_ENVIRONMENT=TEPTRIS_INCLUDE=libteptris-src/src/include TEPTRIS_LIBDIR=libteptris-src/build/src"

elif [ "${CELL_OS}" = "Windows" ]; then
  # Version-specific x64 wheels consume the /GL archive with the trained
  # pgd (setup.py adds /LTCG /USEPROFILE when TEPTRIS_MSVC_PGO=1).
  # ARM64 MSVC has no PGO, and the win32 (x86) cell rides the plain
  # archive by policy (ci-lib-build.sh stages bplain as bstatic there).
  if [ "${CELL_PLATFORM}" = "win_amd64" ]; then
    echo "CIBW_ENVIRONMENT_WINDOWS=TEPTRIS_INCLUDE=libteptris-src/src/include TEPTRIS_LIBDIR=libteptris-src/bstatic/src TEPTRIS_MSVC_PGO=1 TEPTRIS_PGD=libteptris-src/bpgd/train.pgd"
  else
    echo "CIBW_ENVIRONMENT_WINDOWS=TEPTRIS_INCLUDE=libteptris-src/src/include TEPTRIS_LIBDIR=libteptris-src/bstatic/src"
  fi
fi
