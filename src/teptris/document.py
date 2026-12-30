"""Retained-document tooling: path lookup and values (engine 0.3.42),
source-map spans and multi-error diagnostics (engine 0.3.40+), and CST
format-preserving edits (engine 0.3.41+).

``teptris.loads_doc(data)`` returns a `Doc` — the retained engine document
(parsed straight into the engine DOM, no Python objects materialized).
Over that handle:

- ``doc.get(path)`` -> the value at a TOML path, materialized exactly as
  :func:`teptris.loads` does (``dict`` / ``list`` / scalars / datetimes),
  or ``None`` when the path does not resolve (engine teptris#259);
- ``doc.sourcemap()`` -> `list[Span]`: every statement span of the source,
  in source order (engine teptris#250) — key/value lines, ``[table]`` and
  ``[[array-of-tables]]`` headers, comments (full-line and trailing);
- ``doc.span(path)`` -> ``(start, end)`` byte offsets of the statement
  that directly defines the node ``path`` resolves to (a key/value's
  value bytes or a ``[table]`` / ``[[array-of-tables]]`` header), or
  ``None``;
- ``doc.set_value(path, text)`` / ``doc.table_set(path, key, text)`` /
  ``doc.table_remove(path, key)`` / ``doc.array_append(path, text)`` —
  the CST mutations (engine 0.3.41, teptris#252), taking TOML value text
  that the engine validates;
- ``doc.rename_key(table_path, key, new_key)`` and
  ``doc.remove_table(path)`` — the CST key rename and section removal
  (engine 0.3.42, teptris#260);
- ``doc.emit_preserving()`` -> ``str``: the original bytes with every
  untouched statement written back verbatim and only the edits spliced
  (comments, blank lines, spacing and CRLF endings survive).

``teptris.validate(toml, *, strict_toml_1_0=False)`` is the multi-error
recovery pass (engine teptris#249): every confirmed error in source
order as `Diagnostic`s, optionally under the strict TOML 1.0 grammar.

Path syntax (every ``Doc`` path argument — ``get``, ``span`` and the
CST mutations — is the engine-owned TOML path grammar, teptris#259): a
dotted path from the document root. A component is bare (``owner``),
``'literal'`` (taken verbatim) or ``"basic"`` (TOML basic-string escapes
decoded); a ``.`` inside quotes does not split. Whitespace around
components and dots is ignored. A table component is a key; an array
component is a 0-based decimal index — arrays of tables included
(``items.0.sku``, ``arr.2``). ``""`` addresses the root. A malformed
path raises ``ValueError``; a path that does not resolve yields ``None``
from ``get``/``span`` and raises ``ValueError`` from the mutators.
"""
from __future__ import annotations

from typing import Any, NamedTuple

from ._native import array_append as _array_append
from ._native import diagnostics as _diagnostics
from ._native import emit_preserving as _emit_preserving
from ._native import get as _get
from ._native import remove_table as _remove_table
from ._native import rename_key as _rename_key
from ._native import set_value as _set_value
from ._native import sourcemap as _sourcemap
from ._native import span as _span
from ._native import table_remove as _table_remove
from ._native import table_set as _table_set


class Span(NamedTuple):
    """One statement span of a document's source map (engine 0.3.40+).

    ``kind`` is ``"keyvalue"`` (a ``key = value`` line), ``"table"``
    (``[name]``), ``"table_array"`` (``[[name]]``) or ``"comment"``
    (full-line or trailing). ``start``/``end`` are UTF-8 byte offsets
    into the parse input (``line`` and ``column`` are 1-based); ``key``
    is the dotted path text as written (``None`` for a comment),
    ``key_start``/``key_end`` and ``value_start``/``value_end`` delimit
    its bytes (the value span is meaningful for ``keyvalue`` only).
    """

    kind: str
    start: int
    end: int
    line: int
    column: int
    key: str | None
    key_start: int
    key_end: int
    value_start: int
    value_end: int

    @property
    def keyvalue(self) -> bool:
        """True for a ``key = value`` statement."""
        return self.kind == "keyvalue"


class Diagnostic(NamedTuple):
    """One confirmed parse error from :func:`validate` (engine 0.3.40+).

    ``status`` is the engine status code; ``span`` is the ``(start, end)``
    byte-offset pair of the offending position (E5).
    """

    status: int
    line: int
    column: int
    message: str
    span: tuple[int, int]


class Doc:
    """A retained engine document from :func:`teptris.loads_doc`.

    No Python objects are materialized: the parsed DOM and a private copy
    of the source bytes live in the engine. :func:`teptris.dumps_doc` is
    the canonical round trip; the methods below expose the source map and
    the CST format-preserving mutation path over the same handle.
    """

    __slots__ = ("_capsule",)

    def __init__(self, capsule: Any) -> None:
        self._capsule = capsule

    def __repr__(self) -> str:
        return "<teptris.Doc>"

    def sourcemap(self) -> list[Span]:
        """Every statement span of the source, in source order."""
        return [Span(*row) for row in _sourcemap(self._capsule)]

    def get(self, path: str) -> Any:
        """The value at the TOML path ``path``, materialized exactly as
        :func:`teptris.loads` does (``dict`` / ``list`` / ``str`` /
        ``int`` / ``float`` / ``bool`` / datetime / date / time).

        Returns ``None`` when the path does not resolve; raises
        ``ValueError`` on a malformed path (the engine's path grammar —
        see the module docstring)."""
        return _get(self._capsule, path)

    def span(self, path: str) -> tuple[int, int] | None:
        """The ``(start, end)`` byte offsets of the statement that
        directly defines the node ``path`` resolves to: a key/value
        statement's value bytes, or a ``[table]`` / ``[[array-of-tables]]``
        header's bytes (engine lookup + ``teptris_document_node_span``).

        Array-indexed paths resolve too (``items.0.sku``). Returns
        ``None`` when the path does not resolve or the node has no
        statement of its own (the root, implicit or dotted tables,
        elements inside arrays); raises ``ValueError`` on a malformed
        path."""
        return _span(self._capsule, path)

    def set_value(self, path: str, text: str) -> None:
        """Replace the value at ``path`` with the TOML value ``text``
        (``"42"``, ``'"s"'``, ``"'s'"``, ``"{a = 1}"``, ``"[1, 2]"``).

        The text is validated by the engine; a rejected text raises
        ``ValueError`` and leaves the document unchanged. The target must
        be a value — a scalar, inline table or array, not a section or the
        root."""
        _set_value(self._capsule, path, text)

    def table_set(self, path: str, key: str, text: str) -> None:
        """Set ``key`` in the table at ``path``: an existing key's value
        is replaced, an absent key is inserted as a new statement (a
        ``[section]`` table — and the root, ``path == ""`` — gets a
        ``key = value`` line after its last own statement)."""
        _table_set(self._capsule, path, key, text)

    def table_remove(self, path: str, key: str) -> None:
        """Remove ``key`` from the table at ``path``. The statement's
        whole line goes with it (its trailing comment included); the
        comments and blank lines around it stay."""
        _table_remove(self._capsule, path, key)

    def array_append(self, path: str, text: str) -> None:
        """Append one element (TOML value ``text``) to the array value
        at ``path``; the array is re-emitted in canonical form."""
        _array_append(self._capsule, path, text)

    def rename_key(self, table_path: str, key: str, new_key: str) -> None:
        """Rename ``key`` to ``new_key`` in the table at ``table_path``,
        keeping its value and the line's other bytes (engine 0.3.42,
        teptris#260).

        ``key`` and ``new_key`` are decoded key names (not their TOML
        spellings). A ``key = value`` line gets ``new_key``'s canonical
        TOML spelling (bare when possible, quoted otherwise); a dotted
        key line replaces only its last component; an inline-table
        member re-emits wholesale; a fresh key inserted by
        :meth:`table_set` is emitted under the new name. Renaming to the
        same decoded name is a no-op. A rejected rename raises
        ``ValueError`` (absent key, non-table target, ``key`` is a
        section, an invalid or colliding ``new_key``) and leaves the
        document unchanged."""
        _rename_key(self._capsule, table_path, key, new_key)

    def remove_table(self, path: str) -> None:
        """Remove the section table (``[t]``) or array-of-tables element
        (``[[t]]``) at ``path`` and its whole subtree, format-preserving
        (engine 0.3.42, teptris#260).

        Every header and key/value line of the section's region and its
        descendant sections is dropped whole-line (trailing comments
        included); standalone comment and blank lines between statements
        stay. An array-of-tables array node (``items``) removes the
        whole ``[[items]]`` section (every element). The root, an inline
        table, an implicit parent or any other non-section target raises
        ``ValueError`` and leaves the document unchanged."""
        _remove_table(self._capsule, path)

    def emit_preserving(self) -> str:
        """Emit the document over its own source bytes: every statement
        not touched by a mutator is written back byte-for-byte —
        comments, blank lines, indentation, spacing around ``=``,
        trailing comments and CRLF endings included. Idempotent."""
        return _emit_preserving(self._capsule)


def validate(toml: str | bytes | bytearray, *,
             strict_toml_1_0: bool = False) -> list[Diagnostic]:
    """Every error the engine's recovery pass confirms, in source order
    (``[]`` = a valid document).

    Recovery is statement-level: one broken statement yields one
    diagnostic (cascades are suppressed); semantic errors (duplicate
    keys, redefinitions) are collected too. ``loads`` / ``loads_doc``
    keep raising the first error as ``TOMLDecodeError`` — the first
    diagnostic is that same error (same status, line, column, message
    and span).

    ``strict_toml_1_0=True`` runs the recovery pass under the engine's
    strict TOML 1.0 grammar mode (``TEPTRIS_OPT_STRICT_TOML_1_0``, same
    as ``loads(..., strict_toml_1_0=True)``): the TOML 1.1-legalized
    constructs (``\\e`` / ``\\xNN`` escapes, optional seconds in times,
    newlines/comments/trailing commas inside inline tables) are reported
    as diagnostics. The default (False) is the permissive TOML 1.1
    superset.
    """
    if isinstance(toml, str):
        toml = toml.encode("utf-8")
    elif not isinstance(toml, (bytes, bytearray)):
        raise TypeError("validate() expects str or bytes")
    return [Diagnostic(*row)
            for row in _diagnostics(bytes(toml),
                                    1 if strict_toml_1_0 else 0)]
