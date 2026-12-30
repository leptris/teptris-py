# teptris-py — TOML for Python at libleptris speed

[![ci](https://github.com/leptris/teptris-py/actions/workflows/ci.yml/badge.svg)](https://github.com/leptris/teptris-py/actions/workflows/ci.yml)

**Mission: be the best TOML parser and builder ever made — in C, Ruby,
Rust, and JS — measured, not claimed.** The bar and the family ledger:
[BEST-EVER.md](https://github.com/leptris/teptris/blob/main/BEST-EVER.md).

A native C-extension binding (no ctypes, no fallback) over
[libteptris](https://github.com/leptris/teptris) — the TOML counterpart
of leptris-py (XML) and yeptris-py (YAML). API shape mirrors
`tomllib`/`tomli` (`loads`/`load` raising `TOMLDecodeError`) plus a
`dumps` writer in the `tomli_w` spirit. Datetime mapping mirrors
tomllib: aware/naive `datetime`, `date`, `time`.

Both directions are native: `dumps` walks the object tree in C
through the builder API and emits via the shared engine emitter —
3.5×–14.2× faster than tomli_w on every benchmark shape.

`dumps_json_natural(obj)` emits the host JSON view instead of TOML
(engine 0.3.0): real numbers, booleans, RFC 3339 datetime strings,
non-finite floats as `null` — feedable straight into `json.loads`,
and the engine's fastest emit mode. The engine
implements the TOML 1.1 draft grammar (a strict superset of 1.0)
with 100% toml-test conformance, and parses at ≥3× the best C/C++
competitor on every shape.

`teptris.edit(source, key_path, replacement)` is the format-preserving
edit (engine 0.3.16+): rewrites exactly the value bytes of one
`key = value` line — comments, blank lines, formatting and CRLF
endings survive. Dotted paths address the key (a `[table]` prefix
matches the open section); multiline strings and inline collections
splice (parse-verified). Raises `ValueError` on an absent key or a
malformed span/replacement:

```python
import teptris
teptris.edit('# conf\n[serve]\nport = 8080  # keep\n', 'serve.port', '9090')
# '# conf\n[serve]\nport = 9090  # keep\n'
```

## Retained document, source map and CST edits

`teptris.loads_doc(data)` parses into a retained engine document — a
`Doc` handle with no Python objects materialized. `teptris.dumps_doc(doc)`
is the canonical C-speed roundtrip. Over the same handle (no re-parse):

- **Path lookup** (engine 0.3.42): `doc.get(path)` returns the value at
  a TOML path, materialized exactly as `teptris.loads` does (dict/list/
  scalars/datetimes), or `None` when the path does not resolve; a
  malformed path raises `ValueError`.
- **Source map** (engine 0.3.40): `doc.sourcemap()` returns one `Span`
  per source statement in source order — `kind` (`"keyvalue"`, `"table"`,
  `"table_array"` or `"comment"`), `start`, `end`, `line`, `column`,
  `key` (the dotted path text as written; `None` for a comment),
  `key_start`, `key_end`, `value_start`, `value_end`. Offsets are UTF-8
  byte offsets into the input; line and column are 1-based.
  `doc.span(path)` returns the `(start, end)` byte offsets of the
  statement that directly defines the node the path resolves to — a
  key/value statement's value bytes or a `[table]` / `[[array-of-tables]]`
  header — or `None` when the path does not resolve or the node has no
  statement of its own (root, implicit tables, array elements);
  array-indexed paths (`items.0.sku`) resolve too.
- **CST format-preserving edits** (engine 0.3.41+): `doc.set_value(path,
  text)`, `doc.table_set(path, key, text)`, `doc.table_remove(path, key)`
  and `doc.array_append(path, text)` take TOML value text validated by
  the engine; a rejection raises `ValueError` and leaves the document
  unchanged. `doc.emit_preserving()` (or
  `teptris.dumps_doc_preserving(doc)`) returns the original bytes with
  every untouched statement kept — comments, blank lines, spacing around
  `=`, trailing comments and CRLF endings survive; a replaced value
  takes only its own span, a removed key drops exactly its line, an
  inserted key lands after the owning table's last statement.
- **CST rename and section removal** (engine 0.3.42):
  `doc.rename_key(table_path, key, new_key)` renames a key in place
  (canonical spelling for the new name; dotted-key last component;
  inline tables re-emit wholesale) and `doc.remove_table(path)` removes
  a `[section]` table or `[[array-of-tables]]` element with its subtree
  (an array node removes the whole `[[..]]` section), format-preserving.
  A rejected mutation raises `ValueError` and leaves the document
  unchanged.

Every `Doc` path argument uses the engine's TOML path grammar (engine
0.3.42, teptris#259), dotted from the root: a component is bare
(`owner`), `'literal'` (verbatim) or `"basic"` (TOML escapes decoded);
a `.` inside quotes does not split; whitespace around components and
dots is ignored. A table component is a key, an array component a
0-based decimal index (arrays of tables included: `items.1.x`); `""`
is the root table.

```python
src = '# conf\n[serve]\nport = 8080  # keep\n'
doc = teptris.loads_doc(src)
doc.set_value('serve.port', '9090')
doc.table_set('serve', 'host', "'localhost'")
doc.emit_preserving()
# "# conf\n[serve]\nport = 9090  # keep\nhost = 'localhost'\n"
doc.sourcemap()[1].kind   # 'table'
doc.span('serve.port')    # (22, 26) — the bytes of 8080 in src
doc.get('serve.port')     # 9090
doc.rename_key('serve', 'host', 'hostname')
# "# conf\n[serve]\nport = 9090  # keep\nhostname = 'localhost'\n"
doc.remove_table('serve')
# "# conf\n"
```

## Multi-error diagnostics (engine 0.3.40+)

`teptris.validate(toml)` runs the engine's statement-level recovery pass
and returns every confirmed error in source order as a `Diagnostic`
(`[]` for a valid document): `status` (the engine status code), `line`,
`column`, `message` and `span` (`(start, end)` byte offsets). Semantic
errors (duplicate keys, redefinitions) are collected too; one broken
statement yields one diagnostic. `loads()` / `loads_doc()` keep raising
the first error as `TOMLDecodeError` — the first diagnostic is that
same error. `validate(toml, *, strict_toml_1_0=True)` runs the pass
under the strict TOML 1.0 grammar (the TOML 1.1-legalized constructs —
`\e` / `\xNN` escapes, optional seconds in times, inline-table
newlines/comments/trailing commas — become diagnostics), mirroring
`loads(..., strict_toml_1_0=True)`.

```python
for d in teptris.validate('a = \n[t]\nx = 1\nx = 2\n'):
    print(d.line, d.column, d.message)
# 1 5 expected value
# 4 6 duplicate key 'x' in table 't'
```

## Schema validation (engine 0.3.20+)

`teptris.compile_schema(json)` compiles the JSON Schema 2020-12
practical subset once; the handle validates many documents (the four
TOML/JSON policies are engine contract — `SCHEMAS.md` in libteptris).
Violations come back as dicts with `path` / `schema_path` / `message`;
documents that do not parse raise `TOMLDecodeError`.

```python
schema = teptris.compile_schema('{"properties":{"port":{"type":"integer"}}}')
schema.validate('port = "x"\n')
# [{'path': 'port', 'schema_path': '#/properties.port',
#   'message': 'expected a matching type, found string'}]
schema.valid('port = 8080\n')  # True
```

Compile failures raise `ValueError` carrying the engine's diag JSON
(unsupported constructs are named, never silently ignored).

## Performance (end-to-end, Python tier)

Best-of-12 runs on a GitHub Actions ubuntu-26.04 runner (Python
3.12.16), 2026-12-16, engine v0.3.38, over the generated bench corpus.
The full per-shape tables regenerate on every main push via the
`lang-tier` lane (parse, dumps and native roundtrip tiers).

| Shape | teptris | tomllib (stdlib) | tomlkit (pure) | rtoml (rust) |
| --- | --- | --- | --- | --- |
| array_heavy | 4.23 ms / 170.2 MB/s | 136.98 ms / 5.3 MB/s | 1034.99 ms / 0.7 MB/s | 7.42 ms / 97.1 MB/s |
| cargo_like | 3.16 ms / 112.2 MB/s | 60.04 ms / 5.9 MB/s | 619.09 ms / 0.6 MB/s | 6.07 ms / 58.4 MB/s |
| datetime_heavy | 6.66 ms / 162.6 MB/s | 129.01 ms / 8.4 MB/s | 991.62 ms / 1.1 MB/s | 30.86 ms / 35.1 MB/s |
| deep_tables | 1.82 ms / 133.2 MB/s | 48.65 ms / 5.0 MB/s | 9267.01 ms / 0.0 MB/s | 4.27 ms / 56.9 MB/s |
| mixed | 4.10 ms / 106.4 MB/s | 83.17 ms / 5.2 MB/s | 803.95 ms / 0.5 MB/s | 8.81 ms / 49.5 MB/s |
| scalar_float | 10.08 ms / 145.5 MB/s | 183.65 ms / 8.0 MB/s | 1290.33 ms / 1.1 MB/s | 27.96 ms / 52.5 MB/s |
| scalar_int | 9.30 ms / 137.2 MB/s | 174.94 ms / 7.3 MB/s | 1198.36 ms / 1.1 MB/s | 25.07 ms / 50.9 MB/s |
| scalar_string | 5.66 ms / 229.4 MB/s | 110.65 ms / 11.7 MB/s | 532.52 ms / 2.4 MB/s | 10.42 ms / 124.5 MB/s |
| table_heavy | 8.56 ms / 131.2 MB/s | 205.84 ms / 5.5 MB/s | 2053.76 ms / 0.5 MB/s | 28.11 ms / 40.0 MB/s |

End to end (parse + materialize into Python objects): **1.8-4.6x
rtoml** (the rust-backed incumbent), **18-32x the stdlib's tomllib**,
and 94-5,092x tomlkit per shape. On writes (best-of-40, same run):
`dumps` wins **9 of 9 shapes against rtoml** (1.37-3.86x) and beats
tomli-w 11-32x and tomlkit 17-105x; the retained-document roundtrip
(`loads_doc` + `dumps_doc`) wins 9 of 9 at 3.0-14.0x rtoml's dict
roundtrip.

## Packaging

`pip install teptris` requires CPython >= 3.10 and resolves one of
the version-specific wheels — cp310 through cp314 (+ free-threaded
cp314t) across manylinux/musllinux x86_64 and aarch64, macOS
universal2 (arm64 + x86_64 in one wheel), Windows AMD64 and ARM64,
plus a cp312 wheel for the emulated arches (manylinux armv7l,
ppc64le, s390x, riscv64, i686; musllinux armv7l, i686) and 32-bit
Windows (win32). The platform matrix matches semalume's: manylinux2014
for x86_64, aarch64, armv7l, i686, ppc64le and s390x; musllinux_1_2
for x86_64, aarch64, armv7l and i686; macOS universal2; win32,
win_amd64 and win_arm64. Every wheel builds against
the full C API — no limited-API line — so borrowed UTF-8 reads and
the datetime.h fast paths ship everywhere. The extension statically
links `libteptris`, so each wheel is a single self-contained module
(no shared-library chain). Linux wheels build the engine inside each
container via cibuildwheel so musllinux links musl; the manylinux
wheels carry the maximal tag set (glibc >= 2.17). The macOS universal2
wheel is lipo'd from a PGO arm64 slice and a plain x86_64 slice; the
manylinux2014_i686 cell compiles the engine with the container's cc
(the 32-bit glibc container cannot reach PyPI for cmake/ninja).

Every wheel also carries the engine C SOURCE at `teptris/_engine`
(beside the compiled extension) — the recompile path for rebuilding
against your own environment. The sdist vendors the same tree and
compiles automatically at install.

Every other platform (FreeBSD, Solaris/illumos, any CPython on an
exotic arch) installs the sdist, which vendors the engine and
compiles it with the installing interpreter's compiler — a C compiler
is required, and the build fails loudly without one.

## Many-small batch (`loads_batch`)

Parse a list of TOML documents in ONE C call (`teptris_parse_batch`):

```python
docs = teptris.loads_batch([toml_str_a, toml_str_b, toml_str_c])
# => [dict, dict, dict] — same datetime contract as loads()
```

The first failing document raises `TOMLDecodeError` carrying its
line/column. **Honest perf shape** (benchmark/batch_tier.py): per-doc
`loads` in a tight loop is faster on every measured shape (6.3x on
2000 tiny docs, 3.2x medium, 1.3x large — CPython's per-call overhead
amortizes better than the batch's scratch + object pressure). Use
`loads_batch` for the single API surface, one C crossing, and the
per-doc error report — not for speed.

## Lazy load (`loads_lazy`)

When most of the parsed tree is going to be ignored, `loads_lazy`
returns a `LazyNode` wrapper that materializes host objects only along
the paths actually accessed:

```python
doc = teptris.loads_lazy(big_toml)
# one parse, no dicts/lists materialized yet
sku = doc["items"][0]["sku"].value()   # walks the path; scalars
                                       # materialize at .value()
rest = doc["items"]                    # returns a LazyNode for the array
for it in rest:
    print(it["sku"].value())
# flatten eagerly if you want the same dict-tree shape as loads()
flat = doc.to_dict()
```

`LazyNode` exposes `kind()` ('table' | 'array' | 'scalar'), `value()`
(scalars only — errors on containers), `len()` (containers), iteration
(tables yield `(key, LazyNode)` pairs; arrays yield `LazyNode`s),
`[]` (table key or array index — `None` for absent), and `to_dict()` /
`to_list()` for eager flattening. Datetime values materialize via the
same `datetime.datetime` / `date` / `time` contract as `loads()`. The
document and the borrowed-bytes input are kept alive by the wrapper
until GC.

Same datetime contract as `loads()`. The eager path is the floor for
"flatten everything" workloads; the lazy path is the win for "parse
once, touch a small subset."

## Descriptor (planned-key materialization)

`teptris.Descriptor` (the twin of teptris-ruby's `Teptris::Descriptor`)
compiles a plan tree once, then materializes a whole document against it
in one native pass — unplanned keys are never materialized:

```python
desc = teptris.Descriptor.build({"children": [
    {"name": "name", "kind": "scalar"},
    {"name": "port", "kind": "scalar"},
    {"name": "hosts", "kind": "collection"},          # array of scalars
    {"name": "items", "kind": "nested", "plan": {     # recurses; spans
        "children": [{"name": "id", "kind": "scalar"}]},  # arrays of tables
    {"name": "everything_else", "kind": "raw"},       # untouched subtree
]})
doc = desc.walk(toml_string)
# {"name": "svc", "port": 8080, "hosts": [...], "items": [{"id": 1}, ...],
#  "everything_else": {...} or None}
```

Rows absent from the document read as `None`; keys not in the plan never
appear. `walk` raises `TOMLDecodeError` with `line`/`column` like every
other public path.

## Plan (`plan_build` / `plan_walk`)

`teptris.plan_build` compiles a plan from a row spec and
`teptris.plan_walk` walks documents against it — the twin of
teptris-rs `src/plan.rs` and teptris-ts `planBuild`/`planWalk`
(teptris-py#173), the surface the serialbench matrix prices. Same
engine face as Descriptor (`teptris_plan_build`/`teptris_plan_walk`),
rs/ts dialect and semantics:

```python
plan = teptris.plan_build([
    "name",                                       # str shorthand = scalar
    {"name": "port", "kind": "scalar"},
    {"name": "hosts", "kind": "collection"},      # array of scalars
    {"name": "items", "rows": ["id", "label"]},   # nested: spans arrays
                                                  # of tables too
    {"name": "extra", "kind": "raw"},             # untouched subtree
])
doc = teptris.plan_walk(plan, toml_string)        # str or bytes
# {"name": "svc", "port": 8080, "hosts": [...],
#  "items": [{"id": 1}, ...], "extra": {...}}
```

Results come back typed — real ints/floats/bools/datetimes per the
`loads()` contract — and rows absent from the document (or mismatched
against their planned kind) are **absent** from the output, the rs/ts
"no nulls" semantics. One plan walks any number of documents; the
engine handle is an opaque `Plan` freed with the object. Malformed
specs raise `TypeError`/`ValueError` at build; parse failures raise
`TOMLDecodeError` with `line`/`column`.

## Typing

The package ships `py.typed` (PEP 561) with a `_native.pyi` stub for the
C surface — `mypy`/`pyright` strict consumers type-check out of the box,
and a `mypy` gate runs in CI. `teptris.engine_version()` reports the
linked libteptris version (the C core, not the package version).
`teptris.loads_lazy_batch([...])` is the lazy twin of `loads_batch`.

## Development

`setup.py` links the engine statically when it finds
`libteptris.a`/`teptris.lib` under `TEPTRIS_LIBDIR` (what the wheels
ship); otherwise it falls back to the shared library with an rpath to
its build tree. Point `TEPTRIS_INCLUDE`/`TEPTRIS_LIBDIR` at a C
checkout's build and run the suite:

```sh
cmake -B ../teptris/build -S ../teptris \
    -DCMAKE_BUILD_TYPE=Release -DTEPTRIS_BUILD_SHARED=OFF -DTEPTRIS_BUILD_STATIC=ON
cmake --build ../teptris/build
TEPTRIS_INCLUDE=../teptris/src/include TEPTRIS_LIBDIR=../teptris/build/src \
    python3 setup.py build_ext --inplace
PYTHONPATH=src python3 -m unittest discover -s tests -v
```

Publishing and version numbers are USER release decisions.
