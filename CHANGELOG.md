# Changelog

## 0.3.46.0 (2027-01-02)

- **Engine v0.3.46**: the freestanding wasm wave (teptris#288) — the
  engine gains a freestanding `wasm32-unknown-unknown` build kit
  (`wasm/`) and an exact int64-vs-double schema comparison without
  `long double`. This binding's API is unchanged. Every engine ref
  moves in the same PR (family law); version = {engine 0.3.46}.
  {iteration 0}. No binding API changes.

## 0.3.45.0 (2027-01-01)

- **Engine v0.3.45**: the streaming-writer / emit wave (teptris-rs#127,
  teptris#289) — the engine writer gains the raw-number op (`0x10`,
  exact numeric passthrough), `teptris_writer_drain` for incremental
  sinks and the Ruby `Float#inspect` float style. This binding's API is
  unchanged. Every engine ref moves in the same PR (family law);
  version = {engine 0.3.45}.{iteration 0}. No binding API changes.
## 0.3.44.0 (2027-01-01)

- **Engine v0.3.44**: the small-document wave (teptris#284) — the
  arena's first block is sized for the document instead of a fixed
  64 KiB malloc/free (`small.toml` parse+free 0.30 → 0.24 us, -23%) and
  the streaming writer keeps its first eight frames inline in the
  handle (writer new+feed+finish+free 0.161 → 0.146 us). This binding's
  `loads()` now borrows a str's UTF-8 buffer directly in the C
  extension — no wrapper `encode("utf-8")` copy, and the old
  early-freed keepalive bytes object (a dangling key-view source) is
  gone. Every engine ref moves in the same PR (family law);
  version = {engine 0.3.44}.{iteration 0}. No binding API changes.
## 0.3.43.0 (2026-12-31)

- **Engine v0.3.43**: the fuzz-lane fixes — `teptris_parse_diagnostics`
  caches the error line/BOL cursor instead of rescanning src -> pos per
  error (teptris#271) and `teptris_cst_emit` indexes table entries by
  value instead of scanning the owner table per statement (teptris#274).
  Every engine ref moves in the same PR (family law);
  version = {engine 0.3.43}.{iteration 0}. No binding API changes.
## 0.3.42.0 (2026-12-30)

- **Engine v0.3.42**: the unified TOML path lookup
  (`teptris_document_lookup`, `teptris_node_lookup`,
  `teptris_document_node_span` — teptris#259) and the CST mutators
  `teptris_node_table_rename_key` / `teptris_document_table_remove`
  (teptris#260). Every engine ref moves in the same PR (family law);
  version = {engine 0.3.42}.{iteration 0}.
- **`Doc.get(path)` (teptris-py#200)**: the value at a TOML path,
  materialized exactly as `teptris.loads` does (dict/list/str/int/
  float/bool/datetime/date/time); `None` when the path does not
  resolve; `ValueError` on a malformed path. Routed through
  `teptris_document_lookup`.
- **Engine lookup adoption (teptris-py#200)**: the host path parser
  (`_parse_path`) is gone — every `Doc` path argument (`get`, `span`,
  `set_value`, `table_set`, `table_remove`, `array_append`,
  `rename_key`, `remove_table`) is parsed by the engine: bare,
  basic-quoted (escapes decoded) and literal-quoted key components,
  0-based decimal indices on arrays and arrays of tables
  (`items.0.sku`), whitespace around components and dots ignored.
  `Doc.span(path)` resolves via lookup + `teptris_document_node_span`:
  a key/value statement's value bytes or a `[table]` /
  `[[array-of-tables]]` header, array-indexed paths included; nodes
  with no statement of their own (the root, implicit or dotted tables,
  array elements) and unresolved paths yield `None`.
- **CST mutators (teptris-py#200; teptris#260)**:
  `Doc.rename_key(table_path, key, new_key)` renames a key in place
  (canonical spelling for the new name, a dotted key line replaces only
  its last component, an inline-table member re-emits wholesale, a
  same-name rename is a no-op), and `Doc.remove_table(path)` removes a
  `[section]` table or `[[array-of-tables]]` element with its whole
  subtree (an array node removes the whole `[[..]]` section),
  format-preserving — standalone comment and blank lines around the
  removed region stay. A rejection raises `ValueError` (absent key,
  non-table target, invalid or colliding `new_key`, root/inline/
  implicit section) and leaves the document unchanged.
- **Strict validate (teptris-py#200)**: `teptris.validate(toml, *,
  strict_toml_1_0=False)` passes `TEPTRIS_OPT_STRICT_TOML_1_0` through
  to `teptris_parse_diagnostics`: the TOML 1.1-legalized constructs
  (`\e` / `\xNN` escapes, optional seconds in times, inline-table
  newlines/comments/trailing commas) come back as diagnostics. The
  default stays the permissive TOML 1.1 superset.

## 0.3.41.0 (2026-12-30)

- **Engine v0.3.41**: the concrete syntax tree path — `teptris_options.flags
  = TEPTRIS_OPT_CST`, the node mutators `teptris_node_set_value`,
  `teptris_node_table_set_value`, `teptris_node_table_remove`,
  `teptris_node_array_append` and `teptris_document_emit_preserving`.
  Every engine ref moves in the same PR (family law); the engine also
  carries the source-map (teptris#250) and multi-error diagnostics
  (teptris#249) C APIs from 0.3.40, surfaced below.
- **Source-map spans (teptris-py#194)**: `loads_doc(data)` now returns a
  `Doc` handle. `doc.sourcemap()` returns the engine's byte-exact
  statement spans in source order as a list of `Span` (kind
  `"keyvalue"` / `"table"` / `"table_array"` / `"comment"`, `start`,
  `end`, `line`, `column`, `key`, `key_start`, `key_end`,
  `value_start`, `value_end`; UTF-8 byte offsets into the input, 1-based
  line/column). `doc.span(path)` resolves a dotted path (the `edit()`
  path rules) to the value's `(start, end)` byte offsets, or `None`.
  Both read the retained document — no re-parse.
- **Multi-error diagnostics (teptris-py#195)**: `teptris.validate(toml)`
  runs the engine's statement-level recovery pass and returns every
  confirmed error in source order as a `Diagnostic` (`status`, `line`,
  `column`, `message`, `span` — the `(start, end)` byte offsets);
  `[]` for a valid document. Semantic errors (duplicate keys,
  redefinitions) are collected too. The first diagnostic is the same
  error `loads()` raises, and `loads()` / `loads_doc()` keep raising
  the first error as `TOMLDecodeError` (unchanged).
- **fix(dumps): inline arrays before table sections (teptris-py#197)**:
  `dumps()` raised `TypeError: invalid state` on a dict holding a
  nested table followed by a list value (`{"a": {"x": 1}, "b":
  [1, 2]}`). The fused writer now emits a table's non-AoT lists
  (inline arrays — empty, or not all elements dicts) in the scalar
  pass, before any sub-table section opens, leaving tables and
  arrays-of-tables for the section pass (mirrors teptris-rs's
  `enc_table_scalars` ordering).
- **CST format-preserving edits (teptris-py#196)**: on the `Doc` handle,
  `doc.set_value(path, text)`, `doc.table_set(path, key, text)`,
  `doc.table_remove(path, key)` and `doc.array_append(path, text)` take
  TOML value text validated by the engine, and `doc.emit_preserving()`
  (or `teptris.dumps_doc_preserving(doc)`) returns the original bytes
  with every untouched statement kept — comments, blank lines, spacing
  around `=`, trailing comments and CRLF endings survive; a replaced
  value takes only its own span, a removed key drops exactly its line,
  an inserted key lands after the owning table's last statement. An
  engine rejection raises `ValueError` and leaves the document
  unchanged. Paths are dotted from the root: bare, `'literal'` or
  `"basic"` (escaped) components; a table component is a key, an array
  component a 0-based index (arrays of tables included); `""` is the
  root table. Version = {engine 0.3.41}.{iteration 0}.

## 0.3.40.1 (2026-12-29)

- **fix(dumps): keys over 255 bytes take the builder path** — the fused
  writer's op grammar caps a key at 255 bytes (the length rides in one
  byte), so `dumps()` raised `TypeError: invalid argument` for any
  document carrying a longer key. It now falls back to the builder +
  `teptris_document_emit` path for such documents (the teptris-rs
  `dump` fallback); keys up to 255 bytes keep the fused writer path
  byte-identical. Version = {engine 0.3.40}.{iteration 1}; no engine
  change.

## 0.3.40.0 (2026-12-27)

- **Engine v0.3.40**: strict TOML 1.0 mode — `loads(data, *,
  strict_toml_1_0=False)` routes to the native `loads_mode` which
  parses with `teptris_options.flags = TEPTRIS_OPT_STRICT_TOML_1_0`:
  the TOML 1.1-legalized constructs (`\e` / `\xNN` escapes, optional
  seconds in times, inline-table newlines/comments/trailing commas)
  are rejected with `TOMLDecodeError` (line/column/span), so an
  accepted document is portable to a TOML 1.0-only parser. Default
  stays the permissive TOML 1.1 superset; the default path is
  unchanged. The engine also carries the source-map and multi-error
  diagnostics C APIs (binding surfaces follow). Version = {engine
  0.3.40}.{iteration 0}; every engine ref moves in the same PR
  (family law).

## 0.3.39.1 (2026-12-22)

- **Wheel matrix parity with semalume**: macOS wheels are now
  `universal2` (x86_64 + arm64 in one wheel, replacing the split
  x86_64/arm64 cells) and manylinux2014 `i686` is restored (built in
  the manylinux2014_i686 image with a direct cc engine compile — the
  32-bit manylinux_2_28 container cannot reach PyPI for cmake/ninja).
  The full platform matrix: manylinux2014 x86_64/aarch64/armv7l/i686/
  ppc64le/s390x, musllinux_1_2 x86_64/aarch64/armv7l/i686, macOS
  universal2, win32/win_amd64/win_arm64 (+ riscv64 cp312 kept).
  verify-doctrine now asserts the required platform families and that
  every macOS wheel is a fat universal2 Mach-O with both slices.
  Version = {engine 0.3.39}.{iteration 1}; no binding-source changes.

## 0.3.39.0 (2026-12-21)

- **Engine v0.3.39**: emit string-style option
  (`teptris_emit_options.string_style`, `teptris_document_emit_ex`,
  `teptris_writer_new_ex`): `TEPTRIS_STRING_STYLE_BASIC` emits every
  string value and quoted key as a basic double-quoted string with
  Ruby toml-rb's escaping; the default literal-first output stays
  byte-identical. Version = {engine 0.3.39}; every engine ref moves in
  the same PR (family law). No binding-source changes.

## 0.3.38.0 (2026-12-16)

- **Engine v0.3.38**: emit/writer second fast-path round — cached
  section paths in the streaming writer, zero-copy pending keys,
  pre-sized writer output, SIMD literal-string scan, one-pass
  bare-key/literal writes.
- **dumps encoder**: one reserve + raw span write per writer op
  (the per-byte ob_put path was the array-heavy dump cost): the last
  Python dump cell behind rtoml flips. Version = {engine 0.3.38};
  every engine ref moves in the same PR (family law).

## 0.3.37.0 (2026-12-15)

- **Engine v0.3.37**: emit and writer fast paths — the shared writer
  layer gains a bare-key direct path, a two-digit integer writer and a
  single-reserve literal-string write; the document emitter runs one
  child pass on section-less tables and pre-sizes the output from the
  parse input; the streaming writer recycles section frames through a
  freelist. C emit 281-906 MB/s (was 262-757); competitor pins refresh
  to toml11 v4.4.0 / tomlplusplus v3.5.1; ledger run 7 + the B5 update.
  Version = {engine 0.3.37}.{iteration 0}; every engine ref moves in
  the same PR (family law). No binding-source changes.

## 0.3.36.0 (2026-12-13)

- **Engine v0.3.36**: a string `$id` beginning with `/` no longer
  crashes a base-less compile (teptris_uri_join's network-path branch
  read the NULL base - the extended lane's second find, one day after
  its first). Version = {engine 0.3.36}.{iteration 0}; every engine
  ref moves in the same PR (family law). No binding-source changes.

## 0.3.35.0 (2026-12-12)

- **Engine v0.3.35**: a non-string `$id` in a schema is rejected with
  a diagnostic instead of crashing the compile (a SEGV on base-less
  compiles - the extended fuzz lane's first find, 2026-12-12). Version
  = {engine 0.3.35}.{iteration 0}; every engine ref moves in the same
  PR (family law). No binding-source changes.

## 0.3.34.1 (2026-12-11)

- **musllinux_i686 joins the wheel matrix** (#168 partial resume): the
  suspended i686 musl cell builds and passes its in-container
  smoke+hammer again (cibuildwheel v4.3.5). manylinux_i686 stays
  suspended with sharper evidence - its container now pulls and runs,
  but PyPI is unreachable from inside the 32-bit manylinux container
  (pip reports `from versions: none` for cmake, whose i686 wheels
  exist), and the dnf mirrors are unreachable too; the musl sibling
  reaches PyPI in the same runs. The sdist covers glibc i686.
- Engine pin unchanged (v0.3.34; family law: version =
  {engine 0.3.34}.{iteration 1}). No binding-source changes.

## 0.3.34.0 (2026-12-03)

- **Engine v0.3.34**: the IDNA map pool is emitted as
  compiler-concatenated 4 KB literals instead of one ~17 KB string -
  MSVC caps a single literal (C2026 "string too big") and the
  one-literal form blocked every MSVC-linked consumer. The pool is
  byte-identical; the generator chunks at the source (teptris#221).
  Version = {engine 0.3.34}.{iteration 0}; every engine ref moves in
  the same PR (family law). No binding-source changes.

## 0.3.33.1 (2026-11-24)

- **The plan face over the rs/ts spec shape** (#173): `plan_build(rows) -> Plan`
  and `plan_walk(plan, toml) -> dict` (`teptris.plan`), the flat
  `PlanRowSpec`-style dialect that teptris-rs (`src/plan.rs`) and
  teptris-ts (`planBuild(PlanRowSpec[])`) expose — alongside the
  existing tree-shaped `Descriptor` (the ruby twin). One engine walk
  materializes only the planned keys; absent rows read as None.
- **Publish integrity** (#172): the wheels-only 0.3.30/0.3.31/0.3.33
  releases get their missing sdists backfilled from the original
  cibuildwave artifacts, and the lane assembles a single
  **publish-set** artifact (wheels + sdist, counts asserted) so an
  upload can no longer split the set, with a registry smoke behind it.
- Engine pin unchanged (v0.3.33 — no engine change; family law:
  version = {engine 0.3.33}.{iteration 1}).
- Lanes: lang-tier builds the plain archive (LTO off, PIC on) (#170);
  binding-bench's prev pick walks PyPI for the newest sdist-carrying
  release (#171).

## 0.3.9.1 → 0.3.33.0 (2026-10-25 → 2026-11-23; retro)

The per-release changelog lapsed at 0.3.8.1 for ~25 releases; this
section backfills the line. Per-release detail lives in the engine's
CHANGELOG (each version = the engine pin it declares) and in the git
history; dates are the ride/release commit dates.

- **0.3.9.1** — engine v0.3.9 (inline-table pair separators).
- **0.3.10.1** — engine v0.3.10 (empty-key emission).
- **0.3.11.1** — writer grammar v0.3.11 (array elements carry no key op).
- **0.3.12.1** — engine v0.3.12 (CRLF normalization + the dotted-key depth ceiling).
- **0.3.12.2** — nesting past the engine ceiling raises a named error.
- **0.3.14.0** — engine v0.3.14 (the format-preserving edit).
- **0.3.15.0** — engine v0.3.15 (HH:MM at true EOF overread — the nightly fuzz find).
- **0.3.16.0** — engine v0.3.16 (editor v2; the `teptris.edit` surface).
- **0.3.17.0** — engine v0.3.17 (edit v3: dotted lines under a section).
- **0.3.18.0** — engine v0.3.18 (the ledger release).
- **0.3.19.0** — engine v0.3.19 (the contracts documented).
- **0.3.19.1** — the schema tests run under unittest.
- **0.3.20.0** — the schema face: `compile_schema` / `Schema.validate` over engine 0.3.20.
- **0.3.21.0** — engine 0.3.21 (the taplo parity surface).
- **0.3.22.0** — engine 0.3.22 (the 2026 schema surface).
- **0.3.23.0** — engine 0.3.23 (the built-in metaschemas).
- **0.3.24.0** — engine 0.3.24 (the Unicode property escapes).
- **0.3.25.0** — engine 0.3.25 (dialect-gated format/content).
- **0.3.26.0** — engine 0.3.26 (the long-tail escape fix).
- **0.3.27.0** — engine 0.3.27 (dumps ride).
- **0.3.28.0** — engine 0.3.28 (inline keys).
- **0.3.29.0** — engine 0.3.29.
- **0.3.30.0** — engine 0.3.30.
- **0.3.31.0** — engine 0.3.31 (the win32 ryu fix); riscv64, i686 and win32 join the platform matrix.
- **0.3.32.0** — engine 0.3.32 (wheel pins and version).
- **0.3.33.0** — engine 0.3.33 (the noipa removal unbreaks the LTO link).

## 0.3.8.1 (2026-10-23)

- **Engine v0.3.8**: duplicate-key errors name the enclosing table
  (`duplicate key 'x' in table 'a'` — header-path span, zero-copy)
  plus the Phase-5 error-message audit (ERRORS.md in the engine
  repo). Version = {engine 0.3.8}.{iteration 1}; the pin moves in
  the same PR (family law). No binding-source changes.

## 0.3.7.3 (2026-10-22)

- **The floor rises to CPython >= 3.10** (owner decision): the
  cp39-abi3 wheel line is retired. Every wheel is now
  version-specific (cp310-cp314 + cp314t) and builds against the
  full C API — borrowed UTF-8 reads and the datetime.h fast paths
  ship everywhere; the limited-API branches, the abi3 define
  machinery, and the audit special-casing are deleted rather than
  gated. Emulated arches (armv7l/ppc64le/s390x) ship one cp312 wheel
  each; other minors on those arches resolve to the sdist.
  3.9 users keep 0.3.7.2 (pip resolves it for them).
- Engine pin unchanged (v0.3.7 — no engine change; family law:
  version = {engine 0.3.7}.{iteration 3}).

## 0.3.7.2 (2026-10-21)

- **Zero-copy keys/values on the version-specific wheels**: dumps
  borrows UTF-8 directly (`PyUnicode_AsUTF8AndSize`) on the cp310+
  wheels — no allocation per key or string value; dumps improve on
  every shape (best-of-40, M1 Max: scalar_string -17%, cargo_like
  -10%, deep_tables -9%, scalar_int -7.5%; the datetime win over
  rtoml widens to 1.83x). The cp39-abi3 wheel compiles the branch
  out entirely — nm proves its object references the 3.10+ symbol
  zero times, and abi3audit stays clean. The abi3 wheel's dump path
  is byte-for-byte the same code as 0.3.7.1.
- Engine pin unchanged (v0.3.7 — no engine change; family law:
  version = {engine 0.3.7}.{iteration 2}).

## 0.3.7.1 (2026-10-21)

- **Error spans (E5)**: TOMLDecodeError gains `.span` — the
  machine-readable byte-offset range `(start, end)` of the offending
  position (point spans carry start == end), carried end-to-end from
  the v0.3.7 engine's `teptris_error`. Tooling can now anchor
  diagnostics without reparsing.
- Pins move to v0.3.7 in the same PR (family law) — version =
  {engine 0.3.7}.{iteration 1}.

## 0.3.6.5 (2026-10-20)

- **Native-doc API**: `loads_doc(bytes)` parses into a retained engine
  document (a PyCapsule handle; no Python objects are materialized)
  and `dumps_doc(doc)` emits it with the C emitter. The roundtrip runs
  at pure C speed: **9/9 vs rtoml's dict roundtrip, 3.0-10.1x per
  shape** on the corpus (datetime_heavy 3.49 vs 35.12 ms). The capsule
  owns a private copy of the parse input - the document's keys/values
  are views into it.
- The dict API (`loads`/`dumps`) is unchanged; the native path serves
  the reserialize-without-mutation shape.

## 0.3.6.4 (2026-10-20)

- **abi3 audit cleanliness**: the borrowed-key experiment
  (PyUnicode_AsUTF8/AsUTF8AndSize) is withdrawn - neither symbol is in
  the cp39-abi3 set (abi3audit --strict rejects both; the 0.3.6.2 and
  0.3.6.3 trains failed their audit cells and shipped nothing). dumps
  keys use the allocating AsUTF8String, the abi3-clean form every
  published release has used. Flat-scalar dumps stay at the
  0.3.6.1 standing; the per-key allocation is part of the abi3
  contract's price.

## 0.3.6.1 (2026-10-20)

- **Fused dumps**: `dumps` now walks the dict once into the engine's
  new streaming writer (v0.3.6) — no builder DOM, no second walk.
  Tier result vs rtoml.dumps: wins 5/9 on the corpus (datetime_heavy
  1.6×, scalar_string 1.4×, table_heavy, cargo_like, deep_tables);
  rtoml keeps the flat-scalar shapes (scalar_int 1.5×) — the honest
  gap cell stays open with the per-value-walk lever documented.
- Wheels built from the v0.3.6 engine pin (the writer LE-decode BE fix) (all five workflows, same
  PR per the family law).

## 0.3.4.1 (2026-10-18)

- **Engine v0.3.4** — all five workflow pins move from v0.3.3 to
  v0.3.4: `teptris_plan_build` no longer writes debug output to stderr
  (the v0.3.2 depth gate shipped an unguarded DBG fprintf — one line
  per plan row in every host). Family law: pin moves in the release
  PR — version = {engine 0.3.4}.{iteration 1}.

## 0.3.3.1 (2026-10-18)

- **Engine v0.3.3** — all five workflow pins move from v0.3.1 to
  v0.3.3, carrying the plan depth cap (engine v0.3.2:
  `teptris_plan_build` rejects plans deeper than 512 instead of
  overflowing the stack) and the dom clone NULL-memcpy UB guards
  (engine v0.3.3, found by the new fuzz_dump harness). Family law:
  the pin moves in the release PR — version = {engine 0.3.3}.{iteration 1}.

## 0.3.1.1 (2026-10-16)

- **Corrected engine build**: carries libteptris **0.3.1** for real —
  the 0.3.1.0 train built from the v0.3.0 engine pin while the
  version declared 0.3.1 (the family law: the version declares the
  engine inside). All workflow engine pins move to v0.3.1.
- 0.3.1.0 is a wrong-engine twin and a yank candidate (owner call).
- CI: **pypa/cibuildwheel v3.0.1 → v4.3.1** — the last stale major
  in the family's lanes, verified by the 0.3.1.0 train (26/26 green;
  v4 removed the cpython-freethreading enable group).

## 0.3.1.0 (2026-10-16, WRONG-ENGINE TWIN — yank candidate)

- Intended as the first libteptris **0.3.1** build but the wheel lane's v0.3.0 pin made it carry engine 0.3.0 (the 0.3.1
  bump is CLI tooling — the library surface is unchanged from
  0.3.0, so bindings are behavior-identical).
- CI: **pypa/cibuildwheel v3.0.1 → v4.3.1** — the last stale major
  in the family's lanes, verified by this full train.

## 0.3.0.1 (2026-10-09)

- `dumps_json_natural(obj)` — natural-JSON emit for hosts (engine
  0.3.0's fastest emit mode): real numbers, booleans, RFC 3339
  datetime strings, non-finite floats as `None`. Shared builder
  phase with `dumps`; typed in `_native.pyi`; the ruby twin shipped
  as teptris-ruby 0.3.0.2.

## 0.3.0.0 (2026-10-07)

- **Versioning realignment**: this and future versions follow the
  family law `{engine version}.{binding iteration}` — the version
  declares the engine shipped inside (0.3.0.0 = libteptris 0.3.0,
  first binding build). The engine pin across all workflows moves
  to v0.3.0.
- Carries libteptris 0.3.0 (natural-JSON emit mode in the engine
  API) plus this binding's 0.2.27/0.2.28 content (typing, Descriptor,
  engine_version, loads_lazy_batch, lint cleanup).

## 0.2.28 (2026-10-07)

- Style/lint cleanup of the python layer (ruff, #110): import
  ordering, `collections.abc` imports, PEP 604 unions in annotations
  and the `_native.pyi` stub — no behavior changes.
- CI: ruff gate beside mypy; every wheel's smoke includes the
  200-thread parse hammer (tz-cache under threads; GIL-disabled on
  the free-threaded wheels).

## 0.2.27 (2026-10-05)

- `teptris.__version__` — the installed package version (from
  importlib.metadata; `"0.0.0.dev0"` when running from a source tree).
- `[project.urls]` — Repository / Changelog / Issues links on PyPI.
- `CHANGELOG.md` shipped in the repo (this file).
- CI: every wheel's smoke now runs a 200-thread parse hammer (tz-cache
  under threads on every platform; GIL-disabled on the cp314t wheels).

## 0.2.26 (2026-10-04)

- `teptris.Descriptor` — planned-key materialization (the twin of
  teptris-ruby's `Teptris::Descriptor`): compile a plan tree once,
  materialize documents against it in one native pass; unplanned keys
  are never materialized. Row kinds: `scalar`, `collection`, `nested`
  (spans arrays of tables), `raw`. Absent rows read `None`.
- PEP 561 typing: `py.typed` + `_native.pyi` shipped; `mypy` gate in
  CI. `LazyNode` fully typed (subscript overloads, iteration, len).
- `engine_version()` — the linked libteptris version string.
- `loads_lazy_batch([...])` — the lazy twin of `loads_batch`.
- Windows ARM64 wheels link plain (VS2026 makes the impossible PGO
  request fatal there; VS2022 merely warned).
- README documents all of the above.

## 0.2.25 (2026-09-30)

- 60 wheels: cp314 and free-threaded cp314t lines added on all
  platforms (tz cache lock-guarded for `Py_GIL_DISABLED`).

## 0.2.24 (2026-09-30)

- Datetime leak fix on the generic path (0 blocks; ships everywhere).
- Datetime C-API fast paths on version-specific cp310-cp313 wheels:
  −56% `datetime_heavy` loads, −72% dumps (measured darwin/arm64).
- MSVC PGO (x64) on version-specific Windows wheels; ARM64 plain.
- Two-invocation cibuildwheel architecture (abi3 + version-specific).
