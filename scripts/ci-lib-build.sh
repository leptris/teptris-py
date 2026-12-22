#!/usr/bin/env bash
# Builds the static libteptris archive for the cibuildwheel matrix.
# PGO two-stage everywhere: clang/gcc via the C core script; MSVC via
# a /GL + /GENPROFILE CLI train, with the pgd applied later at the
# setuptools link (setup.py /LTCG /USEPROFILE). Linux cells do NOT
# use this script: cibuildwheel builds inside each container so the
# archive links the container libc (glibc/musl) it ships with.
set -euo pipefail
cd "$(dirname "$0")/.."
SRC=libteptris-src
case "$(uname -s)" in
  Darwin|Linux)
    # PGO two-stage via the C core script (corpus only feeds training)
    python3 "$SRC/scripts/gen_bench_corpus.py" "$SRC/bench-corpus"
    if [ "${TEPTRIS_MACOS_UNIVERSAL:-0}" = "1" ]; then
      # universal2 wheel (semalume-shape matrix): one archive carrying
      # both slices. The native slice takes the PGO build (training
      # runs binaries); the cross slice is a plain Release build; lipo
      # joins them. Deployment targets match cibuildwheel's per-arch
      # wheel floors (x86_64 10.9, arm64 11.0).
      case "$(uname -m)" in
        arm64)  native=arm64;  cross=x86_64 ;;
        x86_64) native=x86_64; cross=arm64  ;;
        *) echo "TEPTRIS_MACOS_UNIVERSAL: unsupported host $(uname -m)" >&2; exit 1 ;;
      esac
      native_min=$([ "$native" = "arm64" ] && echo 11.0 || echo 10.9)
      cross_min=$([ "$cross" = "arm64" ] && echo 11.0 || echo 10.9)
      TEPTRIS_PGO_LTO=1 bash "$SRC/scripts/build-pgo.sh" \
        "$SRC" "$SRC/build" "$SRC/bench-corpus" \
        -DCMAKE_OSX_ARCHITECTURES="$native" \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$native_min"
      cmake -S "$SRC" -B "$SRC/bcross" -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_TESTING=OFF -DTEPTRIS_BUILD_CLI=OFF \
        -DTEPTRIS_BUILD_SHARED=OFF -DTEPTRIS_BUILD_STATIC=ON \
        -DTEPTRIS_ENABLE_LTO=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DCMAKE_OSX_ARCHITECTURES="$cross" \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$cross_min" >/dev/null
      cmake --build "$SRC/bcross" -j
      lipo -create "$SRC/build/src/libteptris.a" "$SRC/bcross/src/libteptris.a" \
        -output "$SRC/build/src/libteptris.universal.a"
      mv "$SRC/build/src/libteptris.universal.a" "$SRC/build/src/libteptris.a"
      lipo -info "$SRC/build/src/libteptris.a"
    else
      TEPTRIS_PGO_LTO=1 bash "$SRC/scripts/build-pgo.sh" "$SRC" "$SRC/build" "$SRC/bench-corpus"
    fi
    ;;
  MINGW*|MSYS*)
    # MSVC PGO two-stage (the unix branch delegates to the C core
    # script, which does not wire MSVC - vcvars + pgomgr live here).
    # LNK1268 requires the /GENPROFILE link and the /USEPROFILE link
    # to agree on their option sets (INCREMENTAL, OPT, image kind,
    # EXPORTs...), and the consuming link is the setuptools ext link:
    # a DLL exporting PyInit__native. So the TRAIN is exactly that:
    # a shim PyInit__native + the static /GL archive linked
    # /DLL /LTCG /GENPROFILE, driven by a ctypes loop over the corpus
    # (real parse+emit training), then pgomgr /merge. setup.py adds
    # /LTCG /USEPROFILE:PGD=... at its link when TEPTRIS_MSVC_PGO=1.
    # Ninja inside vcvars (cmake's VS generator finds no VS instance on
    # the runner images; vswhere -products * does)
    VSWHERE="/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"
    VSPATH=$("$VSWHERE" -latest -products '*' -property installationPath)
    [ -n "$VSPATH" ] || { echo "vswhere found no VS install" >&2; exit 1; }
    # TEPTRIS_MSVC_ARCH overrides the target (x86 = the win32 wheel
    # cell); a non-amd64 target takes the plain-archive fallback below
    if [ -n "${TEPTRIS_MSVC_ARCH:-}" ]; then VSARCH=$TEPTRIS_MSVC_ARCH; elif [ "${RUNNER_ARCH:-}" = "ARM64" ]; then VSARCH=arm64; else VSARCH=amd64; fi
    # generate a .cmd and run it: inline cmd //c strings get mangled by
    # msys quote conversion; a file sidesteps quoting entirely
    VCVARS=$(cygpath -w "$VSPATH/VC/Auxiliary/Build/vcvarsall.bat")
    python3 "$SRC/scripts/gen_bench_corpus.py" "$SRC/bench-corpus"
    cat > _pgotrain.py <<'PYEOF'
import ctypes, glob, os
here = os.path.dirname(os.path.abspath(__file__))
bp = os.path.join(here, "libteptris-src", "bpgd")
os.add_dll_directory(bp)
dll = ctypes.CDLL(os.path.join(bp, "train.pyd"), winmode=0)
dll.teptris_parse.restype = ctypes.c_int
dll.teptris_parse.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p,
                              ctypes.POINTER(ctypes.c_void_p)]
dll.teptris_document_emit.restype = ctypes.c_int
dll.teptris_document_emit.argtypes = [ctypes.c_void_p,
                                      ctypes.POINTER(ctypes.c_char_p),
                                      ctypes.POINTER(ctypes.c_size_t)]
dll.teptris_document_free.argtypes = [ctypes.c_void_p]
for path in sorted(glob.glob(os.path.join(here, "libteptris-src",
                                          "bench-corpus", "*.toml"))):
    data = open(path, "rb").read()
    for _ in range(3):
        doc = ctypes.c_void_p()
        if dll.teptris_parse(data, len(data), None, ctypes.byref(doc)) != 0:
            raise SystemExit("train parse failed: " + path)
        buf = ctypes.c_char_p()
        n = ctypes.c_size_t()
        dll.teptris_document_emit(doc, ctypes.byref(buf), ctypes.byref(n))
        dll.teptris_document_free(doc)
print("training ok")
PYEOF
    cat > _build_msvc.cmd <<CMDEOF
@echo on
call "$VCVARS" $VSARCH || exit /b 1
rem /GL comes from the engine's own knobs (TEPTRIS_PROFILE_*), not
rem hand-rolled CFLAGS - the engine wires MSVC PGO per target
rem bplain: plain archive for the abi3 line (its distutils link has
rem no /LTCG, and /GL objects require it)
cmake -B $SRC\bplain -S $SRC -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DTEPTRIS_BUILD_CLI=OFF -DTEPTRIS_BUILD_SHARED=OFF -DTEPTRIS_BUILD_STATIC=ON -DTEPTRIS_ENABLE_LTO=OFF || exit /b 1
cmake --build $SRC\bplain || exit /b 1
rem legacy path compat: ci.yml builds against libteptris-src/build/src
xcopy /e /i /y $SRC\bplain $SRC\build || exit /b 1
rem bstatic: /GL archive for the PGO-consuming version-specific link.
rem ARM64 MSVC has NO PGO (LNK4256: not available in this edition), and
rem the x86 (win32 wheel) cell rides plain by policy - both fall back
rem to the plain archive at the same path and skip training.
if NOT "$VSARCH" == "amd64" (
  xcopy /e /i /y $SRC\bplain $SRC\bstatic || exit /b 1
  cd /d %CD% && exit /b 0
)
cmake -B $SRC\bstatic -S $SRC -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DTEPTRIS_BUILD_CLI=OFF -DTEPTRIS_BUILD_SHARED=OFF -DTEPTRIS_BUILD_STATIC=ON -DTEPTRIS_ENABLE_LTO=OFF -DTEPTRIS_PROFILE_USE=ON || exit /b 1
cmake --build $SRC\bstatic || exit /b 1
cmake -B $SRC\btrain -S $SRC -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DTEPTRIS_BUILD_CLI=OFF -DTEPTRIS_BUILD_SHARED=OFF -DTEPTRIS_BUILD_STATIC=ON -DTEPTRIS_ENABLE_LTO=OFF -DTEPTRIS_PROFILE_TRAIN=ON || exit /b 1
cmake --build $SRC\btrain --target teptris || exit /b 1
mkdir $SRC\bpgd 2>nul
echo void PyInit__native(void){} > $SRC\btrain\train_shim.c || exit /b 1
cl /O2 /c /Fo$SRC\btrain\train_shim.obj $SRC\btrain\train_shim.c || exit /b 1
rem WHOLEARCHIVE: the shim references no engine symbols, so member-wise
rem pull would leave nothing to instrument (LNK1264). Link through the
rem cl driver with /MD: bare link omits the DLL-CRT defaults the /MD
rem engine objects expect (__imp_realloc & friends, LNK2001).
rem linker-only flags go after /link; cl eats everything before it
cl /LD /MD /O2 /Fe:$SRC\bpgd\train.pyd $SRC\btrain\train_shim.obj /link /LTCG /GENPROFILE /INCREMENTAL:NO /OPT:REF /OPT:ICF /NODEFAULTLIB:libcmt.lib /EXPORT:PyInit__native /EXPORT:teptris_parse /EXPORT:teptris_document_emit /EXPORT:teptris_document_free /WHOLEARCHIVE:$SRC\btrain\src\teptris.lib || exit /b 1
python _pgotrain.py || exit /b 1
rem stage the VC redist CRT beside the pyd so its dependencies resolve
for /d %%r in ("$VSPATH"\VC\Redist\MSVC\*) do if exist "%%r\$VSARCH\Microsoft.VC143.CRT" xcopy /y "%%r\$VSARCH\Microsoft.VC143.CRT\*.dll" $SRC\bpgd\ >/dev/null
cd /d $SRC\bpgd || exit /b 1
pgomgr /merge train.pgd || exit /b 1
CMDEOF
    cmd //c _build_msvc.cmd
    rc=$?
    rm -f _build_msvc.cmd _pgotrain.py
    exit $rc
    ;;
  *) echo "unsupported platform: $(uname -s)" >&2; exit 1 ;;
esac
ls -la "$SRC/build/src/"
