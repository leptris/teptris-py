# Publishing checklist (the shared release train)

The release train is the shared `leptris/.github` python-wheel-release
workflow (`docs/runtime-native-release.md`), called by
`.github/workflows/release.yml`. Everything the train reads comes from
`leptris-runtime.toml` (the SSOT: engine pin, package version, floor,
minors, free-threaded minor, platform list).

One release = ONE delivery unit: **wheels + sdist together** (teptris-py
#172: 0.3.30/31/33 shipped wheels-only because the upload grabbed the
wheels and skipped the sdist; the wheel smokes stayed green because they
install wheels). The shared `verify` job assembles the single
`python-publish-set` artifact (wheels + sdist, asserted both halves)
and the `publish` job uploads every file in it.

## Cutting a release

1. **Bump the version in one PR** — `leptris-runtime.toml`
   (`package_version` + `engine_version`) and `pyproject.toml`
   (`[project].version`) together; the plan job fails on any drift.
2. **Rehearse in the PR** — `release-dryrun.yml` runs the full
   plan / sdist (+ self-test) / wheel matrix / verify gate with
   `publish: false` (no tag, no release, no upload).
3. **Merge to main** — the version bump landing on main (`pyproject.toml`
   / `leptris-runtime.toml` path) triggers `release.yml` with
   `publish: true`. It can also be dispatched manually
   (`gh workflow run release.yml -R leptris/teptris-py`).

The shared publish job is check-first and idempotent: it compares the
publish-set filenames with the PyPI release's live files, creates the
tag `v{package_version}` only when missing, and creates the GitHub
release with the wheel + sdist assets. The PyPI upload itself runs in
the caller-side `pypi-publish` job (`release.yml`, `environment: pypi`,
`pypa/gh-action-pypi-publish` with `skip-existing` so a resumed upload
adds what is missing) — the shared call passes `pypi_upload: false`
because PyPI's trusted-publisher check matches the OIDC
`job_workflow_ref` claim and a reusable workflow cannot be the trusted
publisher's workflow (warehouse#11096).

## Owner setup (once per repo)

- **PyPI Trusted Publisher** for project `teptris`: owner `leptris`,
  repository `teptris-py`, workflow filename `release.yml`,
  environment `pypi`.
- The registration must name this repo's `release.yml` (the caller) and
  the upload must run in a job defined in that file — it does
  (`pypi-publish`, `pypi_upload: false` on the shared call). The earlier
  in-shared-workflow upload was rejected with `invalid-publisher`
  (reusable workflow not supported by PyPI Trusted Publishing); with
  the caller-side job the OIDC claims carry `workflow_ref` and
  `job_workflow_ref` both pointing at `teptris-py/.../release.yml`.

## Post-publish (before calling the wave done)

1. **Published-wheel smoke** — `wheel-smoke.yml` runs automatically when
   the release workflow completes: installs the PUBLISHED wheels from
   PyPI on each platform family (glibc linux, musl alpine container,
   macOS, Windows), asserts `teptris.__version__` == the published
   version and `teptris.engine_version()` == the SSOT `engine_version`,
   and runs `scripts/runtime_smoke.py`.
2. **Registry smoke — both halves on PyPI** (the #172 gate):

   ```
   python3 scripts/publish_smoke.py {version}
   ```

   `OK` requires live wheels AND a live sdist on the registry. Exit
   nonzero on any wheels-only release; `--all` sweeps every shipped
   version.

## Repairing a partial / wheels-only release

The shared publish job resumes a partial upload on the next run
(check-first guard + `skip-existing`): re-dispatch `release.yml` for the
same version. PyPI accepts a NEW filename on an EXISTING version — no
re-release needed:

1. Find the original run:
   `gh run list -R leptris/teptris-py --workflow release`.
2. Download the ORIGINAL missing artifact (`python-publish-set` or the
   `python-sdist` artifact) — never rebuild at HEAD and hand-rename
   (the sdist must carry the released binding version):
   `gh run download <run-id> -R leptris/teptris-py -n python-publish-set -D dist`
   or `twine upload dist/teptris-<ver>.tar.gz`.
3. Re-run `python3 scripts/publish_smoke.py {version}` — it must exit 0.
