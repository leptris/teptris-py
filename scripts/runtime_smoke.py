#!/usr/bin/env python3
"""runtime_smoke.py — the installed-package round-trip.

The shared runtime contract (docs/runtime-native-release.md in
leptris/.github): import the INSTALLED package by name, round-trip a
parse, exit non-zero on failure. Run by the sdist self-test,
cibuildwheel's test command and the published-wheel smoke — always from
a directory that is not the checkout, so the import resolves to the
installed copy.
"""
from __future__ import annotations

import os
import sys
import threading

import teptris


def main() -> int:
    doc = (
        "x = 1979-05-27T07:32:00-07:00\n"
        "y = 1979-05-27T07:32:00+05:30\n"
        "[m]\n"
        "k = 1.5\n"
        "t = 07:32\n"
    )
    d = teptris.loads(doc)
    assert d["x"].utcoffset().total_seconds() == -25200
    assert d["y"].utcoffset().total_seconds() == 19800
    again = teptris.loads(teptris.dumps(d))
    assert again == d, f"round-trip mismatch: {again!r} != {d!r}"

    # the free-threaded wheels parse concurrently without the GIL
    errors: list[BaseException] = []

    def worker() -> None:
        try:
            teptris.loads(doc)
        except BaseException as exc:  # surface any failure to the main thread
            errors.append(exc)

    threads = [threading.Thread(target=worker) for _ in range(32)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errors, f"concurrent parse failed: {errors[0]!r}"

    want = os.environ.get("ENGINE_VERSION", "").strip()
    if want:
        got = teptris.engine_version()
        norm = lambda v: str(v).strip().lstrip("vV")  # noqa: E731
        assert norm(got) == norm(want), f"engine version {got!r} != {want!r}"

    print(
        f"runtime smoke OK: teptris {teptris.__version__} "
        f"(engine {teptris.engine_version()})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
