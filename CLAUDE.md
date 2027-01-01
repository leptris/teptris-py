# CLAUDE.md — teptris-py

## Mission

Be the best TOML parser and builder ever made — in C, Ruby, Rust, and
JS — measured, not claimed. This binding's bar, and the family
ledger/plan, live in the engine's
[BEST-EVER.md](https://github.com/leptris/teptris/blob/main/BEST-EVER.md).
"At parity" or "unmeasured" is an open gap.

## Operating laws (this binding)

- Version = `{engine version}.{binding iteration}` (current: 0.3.44.0 =
  engine 0.3.44, iteration 0). The pin and the package version live in
  **`leptris-runtime.toml`** (the SSOT, docs/runtime-native-release.md in
  leptris/.github) — no workflow carries a literal engine ref; every CI
  lane reads the pin from the SSOT, and **a version bump edits the SSOT
  and pyproject.toml together**.
- Releases: a version bump landing on main (`pyproject.toml` /
  `leptris-runtime.toml`) fires `release.yml`, the caller of the shared
  `leptris/.github` python-wheel-release workflow (sdist + the semalume
  platform matrix, packaging-doctrine + completeness gate, tag
  `v{version}`, GitHub release, PyPI Trusted Publishing upload of the
  whole set — wheels + sdist together, #172). PRs touching the release
  machinery rehearse it via `release-dryrun.yml`; `wheel-smoke.yml`
  smokes the published wheels from PyPI after a release. The upload unit
  is the shared workflow's `python-publish-set` artifact (wheels + sdist
  TOGETHER); the registry smoke (`scripts/publish_smoke.py {version}`)
  must pass post-publish. The upload runs in this repo's caller-side
  `pypi-publish` job (`environment: pypi`, `pypa/gh-action-pypi-publish`,
  PEP 740 attestations by default) on the shared workflow's
  `python-publish-set` artifact — `pypi_upload: false` on the shared
  call, because PyPI's trusted-publisher check matches the
  `job_workflow_ref` claim and a reusable workflow cannot be the
  trusted publisher's workflow (warehouse#11096; see
  docs/PUBLISHING.md).
- Every release is gated by a published-wheel smoke: install from
  PyPI, loads/dumps roundtrip, `teptris.engine_version()` == the pin,
  datetime materialization is real (`datetime.time` for local times),
  and zero bytes on stdout/stderr.
- API shape mirrors `tomllib`/`tomli` (`loads` raising
  `TOMLDecodeError`) + Descriptor; the native extension IS the
  binding — no fallback, ever.
- Bench doctrine: vs tomllib/rtoml, best-of-≥40, numbers carry
  date+host.
- All changes through PRs (rebase-merge); the full wheel train
  rehearses in the PR when release machinery changes.
