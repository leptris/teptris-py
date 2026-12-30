"""teptris — TOML for Python at libleptris speed.

Native extension over libteptris (C11 TOML 1.1 grammar), no fallback. API shape
mirrors tomllib/tomli: loads(str|bytes) -> dict raising TOMLDecodeError;
dumps(obj) -> str in the tomli_w spirit, and dumps_json_natural(obj)
-> str for the host JSON view (real numbers, booleans, RFC 3339
datetime strings, non-finite floats as null — engine 0.3.0's
fastest emit mode). Datetime mapping mirrors
tomllib: aware/naive datetime, date, time.

Lazy twin: loads_lazy(str|bytes) -> LazyNode (teptris#79) — one parse,
host objects materialize only along the paths actually accessed.
"""
from __future__ import annotations

from collections.abc import Sequence
from importlib.metadata import PackageNotFoundError
from importlib.metadata import version as _pkg_version
from typing import Any, BinaryIO, Union

try:
    __version__ = _pkg_version("teptris")
except PackageNotFoundError:  # running from a source tree
    __version__ = "0.0.0.dev0"

from ._native import DecodeError as _DecodeError
from ._native import LazyNode, dumps_json_natural
from ._native import compile_schema as _compile_schema
from ._native import dumps as _dumps_native
from ._native import dumps_doc as _dumps_doc
from ._native import emit_preserving as _emit_preserving
from ._native import schema_validate as _schema_validate


def dumps(obj: Any) -> str:
    # name the engine's 512 ceiling: the C walk raises Python's bare
    # RecursionError, which reads as a host bug rather than a
    # document shape (ruby's binding names it the same way)
    try:
        return _dumps_native(obj)
    except RecursionError as exc:
        raise ValueError(
            "nesting too deep (> 512; the value's nesting exceeds the "
            "engine ceiling)"
        ) from exc
from ._native import edit as _edit_native
from ._native import engine_version as _engine_version
from ._native import loads as _loads
from ._native import loads_batch as _loads_batch
from ._native import loads_doc as _loads_doc
from ._native import loads_lazy as _loads_lazy
from ._native import loads_mode as _loads_mode

TomlInput = Union[str, bytes, bytearray]


class TOMLDecodeError(_DecodeError, ValueError):
    """Raised on malformed input. Carries ``line`` / ``column`` (1-based)
    for the failure position; 0 when the engine could not attribute one.
    ``span`` is the machine-readable byte-offset range of the offending
    position ``(start, end)`` - point spans carry start == end (E5)."""

    line: int
    column: int
    span: tuple[int, int]


def _decode_error(e: _DecodeError) -> TOMLDecodeError:
    err = TOMLDecodeError(str(e))
    err.line = getattr(e, "line", 0)
    err.column = getattr(e, "column", 0)
    err.span = getattr(e, "span", (0, 0))
    return err


def loads_doc(data: TomlInput) -> Doc:
    """Parse into a RETAINED engine document (a opaque handle; no
    Python objects are materialized). Pair with dumps_doc() for a
    roundtrip that runs entirely at C speed - reserialization of an
    unchanged document skips both host-object walks.

    The Doc handle also carries the tooling face: get(path) (engine
    0.3.42 path lookup), sourcemap() / span(path) (source-map spans,
    engine 0.3.40), the CST mutations (set_value / table_set /
    table_remove / array_append, engine 0.3.41; rename_key /
    remove_table, engine 0.3.42) and emit_preserving()."""
    if isinstance(data, str):
        data = data.encode()
    if not isinstance(data, (bytes, bytearray)):
        raise TypeError("loads_doc() expects str or bytes")
    try:
        capsule = _loads_doc(bytes(data))
    except _DecodeError as e:
        raise _decode_error(e) from None
    return Doc(capsule)


def dumps_doc(doc: Any) -> str:
    """Emit a loads_doc() document at C speed."""
    if isinstance(doc, Doc):
        doc = doc._capsule
    return _dumps_doc(doc)


def dumps_doc_preserving(doc: Any) -> str:
    """Emit a loads_doc() document over its own source bytes: every
    statement a CST mutator did not touch is written back
    byte-for-byte (comments, blank lines, spacing, CRLF endings) and
    only the edits are spliced. Same as ``doc.emit_preserving()``."""
    if isinstance(doc, Doc):
        return doc.emit_preserving()
    return _emit_preserving(doc)


def loads(data: TomlInput, *, strict_toml_1_0: bool = False) -> dict[str, Any]:
    """Parse TOML into Python objects.

    ``strict_toml_1_0=True`` takes the engine's strict TOML 1.0 grammar
    mode: the constructs TOML 1.1 legalized (``\\e``/``\\xNN`` escapes,
    optional seconds in times, newlines/comments/trailing commas inside
    inline tables) are rejected with TOMLDecodeError, so an accepted
    document is portable to a TOML 1.0-only parser. The default (False)
    is the permissive TOML 1.1 superset."""
    if isinstance(data, str):
        data = data.encode("utf-8")
    elif not isinstance(data, (bytes, bytearray)):
        raise TypeError("loads() expects str or bytes")
    try:
        if strict_toml_1_0:
            return _loads_mode(bytes(data), 1)
        return _loads(bytes(data))
    except _DecodeError as e:
        raise _decode_error(e) from None


class Schema:
    """A compiled JSON Schema (the 2020-12 practical subset; the four
    TOML/JSON policies are engine contract — ``SCHEMAS.md`` in
    libteptris). Compile once, validate many; the engine handle is a
    capsule freed with the object.

    ``validate(toml)`` returns one dict per violation with keys
    ``path`` / ``schema_path`` / ``message`` (empty list = valid);
    ``valid(toml)`` is the boolean form. Documents that do not parse
    raise ``TOMLDecodeError``.
    """

    __slots__ = ("_handle",)

    def __init__(self, handle: Any) -> None:
        self._handle = handle

    def validate(self, data: TomlInput) -> list[dict[str, Any]]:
        import json

        if isinstance(data, bytearray):
            data = bytes(data)
        try:
            raw = json.loads(_schema_validate(self._handle, data))
        except _DecodeError as e:
            raise _decode_error(e) from None
        return [
            {
                "path": v["path"],
                "schema_path": v["schemaPath"],
                "message": v["message"],
            }
            for v in raw
        ]

    def valid(self, data: TomlInput) -> bool:
        return len(self.validate(data)) == 0


def compile_schema(schema_json: str) -> Schema:
    """Compile a JSON Schema for repeated validation. Raises
    ValueError carrying the engine's diag JSON when the schema is
    rejected - unsupported constructs are named, never silently
    ignored."""
    return Schema(_compile_schema(schema_json))


def edit(source: str, key_path: str, replacement: str) -> str:
    """Format-preserving edit: rewrite exactly the value bytes of one
    key = value line; every other byte of the source survives
    (comments, blank lines, formatting, CRLF endings). ``key_path``
    may carry a ``[table]`` prefix (``"t.x"`` edits x inside ``[t]``);
    ``replacement`` is the value's TEXT, validated by the engine.
    Multiline strings and inline collections splice (parse-verified).
    Raises ValueError on an absent key or a malformed
    span/replacement."""
    return _edit_native(source, key_path, replacement)


def loads_batch(docs: Sequence[TomlInput]) -> list[dict[str, Any]]:
    """Parse a list of TOML documents in ONE C call (teptris-ruby#108
    ask 3, the py twin of teptris-ruby's load_batch). Returns a list of
    dicts with the same datetime contract as `loads`. The first failing
    document raises TOMLDecodeError carrying its line/column.

    Honest perf shape (benchmark/batch_tier.py): per-doc `loads` in a
    tight loop is FASTER on every measured shape (CPython's per-call
    overhead amortizes; the batch adds scratch + tight object
    pressure). Reach for loads_batch when you want the single surface,
    one C crossing, and the per-doc error report — not for speed.
    """
    if isinstance(docs, (str, bytes, bytearray)) or not hasattr(docs, "__len__"):
        raise TypeError("loads_batch() expects a list of str or bytes")
    # encode here, not in C: the loop's plain list build beats
    # per-item PyUnicode_AsUTF8String + SetItem inside the C loop
    # (measured 5.6x vs 15.9x vs per-doc on the 2000-doc tiny shape)
    encoded = []
    for d in docs:
        if isinstance(d, str):
            encoded.append(d.encode("utf-8"))
        elif isinstance(d, (bytes, bytearray)):
            encoded.append(bytes(d))
        else:
            raise TypeError("loads_batch() expects str or bytes entries")
    try:
        return _loads_batch(encoded)
    except _DecodeError as e:
        raise _decode_error(e) from None


def loads_lazy(data: TomlInput) -> LazyNode:
    """One parse, host objects materialize only along the paths actually
    accessed (teptris#79). Same datetime contract as `loads`.

    The returned LazyNode wraps the parsed tree; the document and the
    borrowed-bytes input are kept alive by the wrapper until the GC
    drops it. Use `to_dict()` / `to_list()` to flatten eagerly.
    """
    if isinstance(data, str):
        data = data.encode("utf-8")
    elif not isinstance(data, (bytes, bytearray)):
        raise TypeError("loads_lazy() expects str or bytes")
    try:
        return _loads_lazy(bytes(data))
    except _DecodeError as e:
        raise _decode_error(e) from None


def loads_lazy_batch(docs: Sequence[TomlInput]) -> list[LazyNode]:
    """Lazy twin of loads_batch (the py twin of teptris-ruby's
    load_lazy_batch): parse every document, hand back LazyNode wrappers —
    materialization happens only along accessed paths. Same per-doc
    error semantics as loads_lazy: the first failing document raises
    TOMLDecodeError carrying its line/column.

    Unlike loads_batch this is a python-level loop (one C crossing per
    document, no C batch) — the C batch exists in teptris-ruby for
    GVL-slice reasons py does not have. Use it for the surface, not
    for speed.
    """
    if isinstance(docs, (str, bytes, bytearray)) or not hasattr(docs, "__len__"):
        raise TypeError("loads_lazy_batch() expects a list of str or bytes")
    return [loads_lazy(d) for d in docs]


def load(fp: str | bytes | BinaryIO) -> dict[str, Any]:
    read = getattr(fp, "read", None)
    if read is not None:
        # text streams return str; encode like the other entry points
        data = read()
        if isinstance(data, str):
            data = data.encode("utf-8")
        return loads(data)
    # str | bytes here at runtime; BinaryIO never reaches open()
    with open(fp, "rb") as f:  # type: ignore[arg-type]
        return loads(f.read())


from .descriptor import Descriptor
from .document import Diagnostic, Doc, Span, validate
from .plan import Plan, plan_build, plan_walk


def engine_version() -> str:
    """The libteptris engine version string (the C core this wheel
    links, not the teptris package version — see importlib.metadata
    for that). Mirrors teptris-ruby's TOML.engine_version."""
    return _engine_version()


__all__ = ["Descriptor", "Diagnostic", "Doc", "LazyNode", "Plan", "Span",
           "TOMLDecodeError", "dumps", "dumps_doc_preserving",
           "dumps_json_natural", "engine_version", "load", "loads",
           "loads_batch", "loads_lazy", "loads_lazy_batch",
           "plan_build", "plan_walk", "validate"]
