"""Typed surface of the teptris._native C extension."""
from collections.abc import Iterator
from typing import Any, overload

class DecodeError(Exception):
    line: int
    column: int
    span: tuple[int, int]

class LazyNode:
    def kind(self) -> str: ...
    def value(self) -> Any: ...
    def to_dict(self) -> Any: ...
    def to_list(self) -> Any: ...
    # [] : table key (str) or array index (int). Absent table keys
    # read as None; out-of-range array indices raise IndexError.
    @overload
    def __getitem__(self, key: str) -> LazyNode | None: ...
    @overload
    def __getitem__(self, index: int) -> LazyNode: ...
    # iteration: tables yield (key, LazyNode) pairs, arrays yield
    # LazyNodes, scalars raise TypeError
    def __iter__(self) -> Iterator[Any]: ...
    def __len__(self) -> int: ...

def loads(data: str | bytes) -> dict[str, Any]: ...
def loads_mode(data: str | bytes, strict: int = 0) -> dict[str, Any]: ...
def loads_doc(data: bytes) -> object: ...
def dumps_doc(doc: object) -> str: ...
def loads_batch(docs: list[bytes]) -> list[dict[str, Any]]: ...
def loads_lazy(data: bytes) -> LazyNode: ...
def dumps(obj: Any) -> str: ...
def dumps_json_natural(obj: Any) -> str: ...
def engine_version() -> str: ...

def edit(source: str, key_path: str, replacement: str) -> str:
    """Rewrite exactly the value bytes of one key = value line; every
    other byte of the source survives. ValueError on an absent key or
    a malformed span/replacement."""
def sourcemap(doc: object) -> list[tuple[str, int, int, int, int,
                                          str | None, int, int, int, int]]:
    """Every statement span of the document's source, in source order:
    (kind, start, end, line, column, key, key_start, key_end,
    value_start, value_end)."""
def span(doc: object, path: str) -> tuple[int, int] | None:
    """The (start, end) byte offsets of the statement that directly
    defines the node path resolves to (a key/value's value bytes or a
    [t]/[[t]] header); None when it does not resolve or has no
    statement of its own; ValueError on a malformed path."""
def get(doc: object, path: str) -> Any:
    """The value at a TOML path, materialized exactly like loads();
    None when the path does not resolve; ValueError on a malformed
    path."""
def diagnostics(data: bytes, strict: int = 0) -> list[tuple[int, int,
                                                              int, str,
                                                              tuple[int, int]]]:
    """Every error the recovery pass confirms, in source order:
    (status, line, column, message, (start, end)). strict=1 runs the
    pass under the strict TOML 1.0 grammar."""
def set_value(doc: object, path: str, text: str) -> None:
    """Replace the value at the TOML path."""
def table_set(doc: object, path: str, key: str, text: str) -> None:
    """Set or insert key in the table at the TOML path."""
def table_remove(doc: object, path: str, key: str) -> None:
    """Remove key from the table at the TOML path."""
def array_append(doc: object, path: str, text: str) -> None:
    """Append one element to the array value at the TOML path."""
def rename_key(doc: object, path: str, key: str, new_key: str) -> None:
    """Rename key in the table at the TOML path, format-preserving."""
def remove_table(doc: object, path: str) -> None:
    """Remove the [section] table or [[array-of-tables]] element at the
    TOML path with its subtree, format-preserving."""
def emit_preserving(doc: object) -> str:
    """The original bytes with the CST edits spliced."""
def compile_schema(schema_json: str) -> object:
    """Compile a JSON Schema; the handle is an opaque capsule."""
def schema_validate(sch: object, toml: str | bytes) -> str:
    """The engine's JSON array of {path, schemaPath, message} objects
    ([] = valid)."""
def plan_build(rows: list[list[Any]],
               first_row: list[int]) -> object: ...
def plan_emit(plan: object,
              toml: str | bytes) -> dict[str, Any]: ...
