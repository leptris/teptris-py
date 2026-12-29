"""Retained-document tooling: source-map spans and multi-error diagnostics
(engine 0.3.40+), and CST format-preserving edits (engine 0.3.41+).

``teptris.loads_doc(data)`` returns a `Doc` — the retained engine document
(parsed straight into the engine DOM, no Python objects materialized).
Over that handle:

- ``doc.sourcemap()`` -> `list[Span]`: every statement span of the source,
  in source order (engine teptris#250) — key/value lines, ``[table]`` and
  ``[[array-of-tables]]`` headers, comments (full-line and trailing);
- ``doc.span(path)`` -> ``(start, end)`` byte offsets of the value for a
  dotted ``path``, or ``None`` (same textual path rules as `teptris.edit`);
- ``doc.set_value(path, text)`` / ``doc.table_set(path, key, text)`` /
  ``doc.table_remove(path, key)`` / ``doc.array_append(path, text)`` —
  the CST mutations (engine 0.3.41, teptris#252), taking TOML value text
  that the engine validates;
- ``doc.emit_preserving()`` -> ``str``: the original bytes with every
  untouched statement written back verbatim and only the edits spliced
  (comments, blank lines, spacing and CRLF endings survive).

``teptris.validate(toml)`` is the multi-error recovery pass (engine
teptris#249): every confirmed error in source order as `Diagnostic`s.

Path syntax (``doc.set_value`` / ``table_set`` / ``table_remove`` /
``array_append``): a dotted path from the document root. A component is
bare (``owner``), ``'literal'`` (taken verbatim) or ``"basic"`` (TOML
basic-string escapes decoded); a ``.`` inside quotes does not split.
Whitespace around components and dots is ignored. A table component is a
key; an array component is a 0-based integer index — arrays of tables
included (``items.0.sku``, ``arr.2``).
"""
from __future__ import annotations

from typing import Any, NamedTuple

from ._native import array_append as _array_append
from ._native import diagnostics as _diagnostics
from ._native import emit_preserving as _emit_preserving
from ._native import set_value as _set_value
from ._native import sourcemap as _sourcemap
from ._native import span as _span
from ._native import table_remove as _table_remove
from ._native import table_set as _table_set

# the simple escapes of a TOML basic string (1.0 plus 1.1's \e)
_ESCAPES = {
    "b": "\b",
    "t": "\t",
    "n": "\n",
    "f": "\f",
    "r": "\r",
    '"': '"',
    "\\": "\\",
    "e": "\x1b",
}
_HEX_ESCAPE_WIDTHS = {"x": 2, "u": 4, "U": 8}
_HEX_DIGITS = frozenset("0123456789abcdefABCDEF")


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

    def span(self, path: str) -> tuple[int, int] | None:
        """The ``(start, end)`` byte offsets of the value for a dotted
        ``path`` (same textual path rules as :func:`teptris.edit`), or
        ``None`` when no statement matches."""
        return _span(self._capsule, path)

    def set_value(self, path: str, text: str) -> None:
        """Replace the value at ``path`` with the TOML value ``text``
        (``"42"``, ``'"s"'``, ``"'s'"``, ``"{a = 1}"``, ``"[1, 2]"``).

        The text is validated by the engine; a rejected text raises
        ``ValueError`` and leaves the document unchanged. The target must
        be a value — a scalar, inline table or array, not a section or the
        root.
        """
        _set_value(self._capsule, _parse_path(path), text)

    def table_set(self, path: str, key: str, text: str) -> None:
        """Set ``key`` in the table at ``path``: an existing key's value
        is replaced, an absent key is inserted as a new statement (a
        ``[section]`` table — and the root, ``path == ""`` — gets a
        ``key = value`` line after its last own statement)."""
        _table_set(self._capsule, _parse_path(path), key, text)

    def table_remove(self, path: str, key: str) -> None:
        """Remove ``key`` from the table at ``path``. The statement's
        whole line goes with it (its trailing comment included); the
        comments and blank lines around it stay."""
        _table_remove(self._capsule, _parse_path(path), key)

    def array_append(self, path: str, text: str) -> None:
        """Append one element (TOML value ``text``) to the array value
        at ``path``; the array is re-emitted in canonical form."""
        _array_append(self._capsule, _parse_path(path), text)

    def emit_preserving(self) -> str:
        """Emit the document over its own source bytes: every statement
        not touched by a mutator is written back byte-for-byte —
        comments, blank lines, indentation, spacing around ``=``,
        trailing comments and CRLF endings included. Idempotent."""
        return _emit_preserving(self._capsule)


def _parse_path(path: str) -> list[str]:
    """Split a dotted key path into decoded components (see the module
    docstring for the syntax). ``""`` is the empty path: the root."""
    if not isinstance(path, str):
        raise TypeError("path must be a str")
    parts: list[str] = []
    i, n = 0, len(path)
    if n == 0:
        return parts
    while True:
        while i < n and path[i] in " \t":
            i += 1
        if i >= n:
            raise ValueError(f"malformed key path: {path!r}")
        c = path[i]
        if c == '"':
            i += 1
            buf: list[str] = []
            while True:
                if i >= n:
                    raise ValueError(
                        f"unterminated quoted key in path: {path!r}")
                c = path[i]
                if c == '"':
                    i += 1
                    break
                if c == "\\":
                    if i + 1 >= n:
                        raise ValueError(
                            f"unterminated escape in path: {path!r}")
                    esc = path[i + 1]
                    if esc in _ESCAPES:
                        buf.append(_ESCAPES[esc])
                        i += 2
                    elif esc in _HEX_ESCAPE_WIDTHS:
                        width = _HEX_ESCAPE_WIDTHS[esc]
                        digits = path[i + 2:i + 2 + width]
                        if (len(digits) != width
                                or any(ch not in _HEX_DIGITS for ch in digits)):
                            raise ValueError(
                                f"bad \\{esc} escape in path: {path!r}")
                        cp = int(digits, 16)
                        if cp > 0x10FFFF or 0xD800 <= cp <= 0xDFFF:
                            raise ValueError(
                                f"bad \\{esc} escape in path: {path!r}")
                        buf.append(chr(cp))
                        i += 2 + width
                    else:
                        raise ValueError(
                            f"unknown escape \\{esc} in path: {path!r}")
                else:
                    buf.append(c)
                    i += 1
            parts.append("".join(buf))
        elif c == "'":
            j = path.find("'", i + 1)
            if j < 0:
                raise ValueError(f"unterminated quoted key in path: {path!r}")
            parts.append(path[i + 1:j])
            i = j + 1
        else:
            j = i
            while j < n and path[j] not in ". \t":
                j += 1
            if j == i:
                raise ValueError(f"malformed key path: {path!r}")
            parts.append(path[i:j])
            i = j
        while i < n and path[i] in " \t":
            i += 1
        if i >= n:
            break
        if path[i] != ".":
            raise ValueError(f"malformed key path: {path!r}")
        i += 1
    return parts


def validate(toml: str | bytes | bytearray) -> list[Diagnostic]:
    """Every error the engine's recovery pass confirms, in source order
    (``[]`` = a valid document).

    Recovery is statement-level: one broken statement yields one
    diagnostic (cascades are suppressed); semantic errors (duplicate
    keys, redefinitions) are collected too. ``loads`` / ``loads_doc``
    keep raising the first error as ``TOMLDecodeError`` — the first
    diagnostic is that same error (same status, line, column, message
    and span).
    """
    if isinstance(toml, str):
        toml = toml.encode("utf-8")
    elif not isinstance(toml, (bytes, bytearray)):
        raise TypeError("validate() expects str or bytes")
    return [Diagnostic(*row) for row in _diagnostics(bytes(toml))]
