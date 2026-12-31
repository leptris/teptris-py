import datetime as dt
import sys
import unittest

sys.path.insert(0, "src")
import teptris

try:
    import tomli

    HAVE_TOMLI = True
except ImportError:
    HAVE_TOMLI = False


class Loads(unittest.TestCase):
    def test_scalars(self):
        self.assertEqual(
            teptris.loads("a = 1\nb = 1.5\nc = 'x'\nd = true\ne = [1, 2]"),
            {"a": 1, "b": 1.5, "c": "x", "d": True, "e": [1, 2]})

    def test_nested_and_aot(self):
        doc = teptris.loads(
            "root = true\n[a]\nx = 1\n[[aot]]\nn = 'first'\n[[aot]]\nn = 'second'\n")
        self.assertEqual(doc, {
            "root": True, "a": {"x": 1},
            "aot": [{"n": "first"}, {"n": "second"}]})

    def test_datetimes_tomllib_contract(self):
        doc = teptris.loads(
            "o = 1979-05-27T07:32:00Z\nl = 1979-05-27T07:32:00\n"
            "d = 1979-05-27\nt = 07:32:00\n")
        self.assertEqual(doc["o"],
                         dt.datetime(1979, 5, 27, 7, 32, tzinfo=dt.timezone.utc))
        self.assertEqual(doc["l"], dt.datetime(1979, 5, 27, 7, 32))
        self.assertEqual(doc["d"], dt.date(1979, 5, 27))
        self.assertEqual(doc["t"], dt.time(7, 32))

    def test_error_carries_line_column(self):
        with self.assertRaises(teptris.TOMLDecodeError) as cm:
            teptris.loads("a = 1\nb = ?\n")
        self.assertEqual(cm.exception.line, 2)
        self.assertEqual(cm.exception.column, 5)

    def test_dumps_roundtrip(self):
        obj = {"title": "teptris", "nested": {"x": 1},
               "aot": [{"n": 1}, {"n": 2}], "f": 1.5}
        self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)

    def test_dumps_depth_named_error(self):
        # the C walk raises Python's bare RecursionError; the wrapper
        # names the engine's 512 ceiling (matches ruby's contract)
        deep = {"v": 1}
        for _ in range(5000):
            deep = {"n": deep}
        with self.assertRaises(ValueError) as cm:
            teptris.dumps(deep)
        self.assertIn("nesting too deep", str(cm.exception))
        # the C walk raises RecursionError; the native translation names
        # the ceiling and keeps the original exception as the cause
        self.assertIsInstance(cm.exception.__cause__, RecursionError)

    def test_dumps_mixed_array_regression(self):
        # the engine writer v0.3.10 read the array-element null-key
        # marker as a genuine empty key; the stale pending key then
        # tripped the inline-element guard ([1, {c = "x"}] failed
        # ERR_ARG). Grammar v0.3.11: array elements carry no key op.
        obj = {"b": [1, {"c": "x"}]}
        self.assertEqual(teptris.dumps(obj), "b = [1, {c = 'x'}]\n")
        self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)

    def test_dumps_empty_key(self):
        # quoted empty keys are legal TOML (parse side accepted '' = 1
        # all along); the writer op-stream used to conflate the empty
        # key with no pending key and fail ERR_ARG (engine v0.3.10 fix)
        self.assertEqual(teptris.dumps({"": 1}), "'' = 1\n")
        self.assertEqual(teptris.loads("'' = 1\n"), {"": 1})
        self.assertEqual(
            teptris.dumps({"m": {"": 1, "b": 2}}),
            "[m]\n'' = 1\nb = 2\n")

    def test_bytes_input(self):
        self.assertEqual(teptris.loads(b"a = 1"), {"a": 1})

    @unittest.skipUnless(HAVE_TOMLI, "tomli not installed")
    def test_tomli_parity(self):
        cases = [
            "a = 1\nb = -2\nc = 0xFF\n",
            "s = 'lit'\nt = \"esc\\t\"\n",
            "f = 3.14\ng = 1e6\n",
            "[t]\nx = 1\n[t.u]\ny = [1, 2]\n",
            "[[a]]\nn = 1\n[[a]]\nn = 2\n",
            "d = 1979-05-27\no = 1979-05-27T07:32:00Z\nl = 1979-05-27T07:32:00\nt = 07:32:00\n",
            "k.'quoted key' = 1\n",
        ]
        for i, doc in enumerate(cases):
            with self.subTest(case=i):
                self.assertEqual(teptris.loads(doc), tomli.loads(doc))


if __name__ == "__main__":
    unittest.main()


class Dumps(unittest.TestCase):
    def test_scalars_and_roundtrip(self):
        obj = {"s": "hello", "i": -42, "f": 3.14, "b": True,
               "arr": [1, 2.5, "x"], "sub": {"k": 1}}
        self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)

    def test_datetimes_exact(self):
        import datetime as dt
        tz = dt.timezone(dt.timedelta(hours=5, minutes=30))
        obj = {"aware": dt.datetime(2026, 9, 15, 10, 30, 15, 500000, tzinfo=tz),
               "naive": dt.datetime(2026, 9, 15, 10, 30, 15),
               "d": dt.date(2026, 9, 15),
               "t": dt.time(7, 32)}
        out = teptris.dumps(obj)
        self.assertIn("aware = 2026-09-15T10:30:15.5+05:30", out)
        self.assertIn("naive = 2026-09-15T10:30:15", out)
        self.assertEqual(teptris.loads(out), obj)

    def test_float_edges(self):
        import math
        obj = {"zero": 0.0, "neg_zero": -0.0, "nan": float("nan"),
               "inf": float("inf"), "neg_inf": float("-inf")}
        out = teptris.loads(teptris.dumps(obj))
        self.assertEqual(out["zero"], 0.0)
        self.assertTrue(math.copysign(1.0, out["neg_zero"]) < 0)
        self.assertTrue(math.isnan(out["nan"]))
        self.assertEqual(out["inf"], float("inf"))
        self.assertEqual(out["neg_inf"], float("-inf"))

    def test_mixed_and_aot(self):
        obj = {"mix": [{"q": 1}, 2], "nested": [[1, 2], [3]],
               "aot": [{"n": 1}, {"n": 2}]}
        out = teptris.dumps(obj)
        self.assertIn("mix = [{q = 1}, 2]", out)
        self.assertIn("nested = [[1, 2], [3]]", out)
        self.assertEqual(teptris.loads(out), obj)

    def test_table_then_inline_array_order(self):
        # teptris-py#197: a table's own inline arrays are values and are
        # emitted before any sub-table section opens (once a section
        # is open the writer rejects a late root-level array op)
        obj = {"a": {"x": 1}, "b": [1, 2]}
        out = teptris.dumps(obj)
        self.assertEqual(out, "b = [1, 2]\n[a]\nx = 1\n")
        self.assertEqual(teptris.loads(out), obj)

        # every non-AoT list shape takes the same pass-1 path
        for arr in ([], [[1, 2]], [{"y": 2}, 3], ["s", 1]):
            with self.subTest(arr=arr):
                obj = {"a": {"x": 1}, "b": arr}
                self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)

        # arrays of tables stay sections (pass 2), after tables
        obj = {"a": {"x": 1}, "b": [{"y": 2}]}
        out = teptris.dumps(obj)
        self.assertEqual(out, "[a]\nx = 1\n[[b]]\ny = 2\n")
        self.assertEqual(teptris.loads(out), obj)

        # a sub-table's own array lands before its sub-sub tables; arrays
        # and AoTs at one level keep their relative order
        obj = {"a": {"x": 1}, "b": [1, 2], "c": {"d": [3]}, "e": [{"f": 1}]}
        out = teptris.dumps(obj)
        self.assertEqual(out, "b = [1, 2]\n[a]\nx = 1\n[c]\nd = [3]\n"
                              "[[e]]\nf = 1\n")
        self.assertEqual(teptris.loads(out), obj)
        obj = {"a": {"arr": [1], "sub": {"z": 2}}, "t": {"x": 1}}
        self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)

    def test_rejects(self):
        with self.assertRaises(TypeError):
            teptris.dumps([1, 2])
        with self.assertRaises(TypeError):
            teptris.dumps({"x": object()})
        with self.assertRaises(TypeError):
            teptris.dumps({1: 2})

    def test_special_strings(self):
        obj = {"esc": "a\"b\\c\nd", "uni": "héllo", "lit": "no 'quotes' here"}
        out = teptris.dumps(obj)
        self.assertIn("\"a\\\"b\\\\c\\nd\"", out)
        self.assertEqual(teptris.loads(out), obj)

    def test_long_keys_fall_back_to_the_builder_path(self):
        # the writer op grammar caps a key at 255 bytes (its length
        # rides in one byte); longer keys take the builder + emitter
        # path, like the teptris-rs dump fallback
        for n in (255, 256, 1000):
            key = "k" * n
            obj = {key: "v", "sub": {key: {"deep": 1}}, "arr": [{key: 2}]}
            self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)
        # a long key after enough containers to spill the op buffer and
        # the deferred list to the heap still takes the fallback cleanly
        obj = {"s": 1}
        obj.update({f"t{i}": {"x": i} for i in range(20)})
        obj["k" * 300] = "v"
        self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)

    def test_many_section_containers_spill_and_keep_order(self):
        # the single-walk table encoder defers section containers
        # (tables / AoTs) past its values; more than 8 spill the deferred
        # list from its stack slots to the heap (teptris-py#205)
        obj = {"s": 1, "arr": [1, 2]}
        sections = []
        for i in range(24):
            if i % 2:
                obj[f"t{i:02d}"] = {"x": i, "sub": {f"k{i}": [i, {"in": i}]}}
                sections.append(f"[t{i:02d}]")
            else:
                obj[f"a{i:02d}"] = [{"n": i}, {"n": i + 1}]
                sections.append(f"[[a{i:02d}]]")
        obj["s2"] = "tail"
        out = teptris.dumps(obj)
        self.assertEqual(teptris.loads(out), obj)
        # values first (scalar + inline array in insertion order), then
        # sections in insertion order
        self.assertTrue(out.startswith("s = 1\narr = [1, 2]\ns2 = 'tail'\n"))
        positions = [out.index(h) for h in sections]
        self.assertEqual(positions, sorted(positions))
        # a nested table with more containers than stack slots too
        obj = {"root": {f"t{i}": {"n": i} for i in range(20)}}
        self.assertEqual(teptris.loads(teptris.dumps(obj)), obj)

    def test_deferred_container_error_cleanup(self):
        # errors raised while values encode, after the deferred list has
        # spilled to the heap, still unwind cleanly
        obj = {f"t{i}": {"x": i} for i in range(20)}
        obj["bad"] = object()
        with self.assertRaises(TypeError) as cm:
            teptris.dumps(obj)
        self.assertIn("cannot dump", str(cm.exception))
        obj = {f"t{i}": {"x": i} for i in range(20)}
        obj[1] = 2
        with self.assertRaises(TypeError) as cm:
            teptris.dumps(obj)
        self.assertIn("keys must be strings", str(cm.exception))
        obj = {f"t{i}": {"x": i} for i in range(20)}
        obj["x"] = {"inner": object()}
        with self.assertRaises(TypeError):
            teptris.dumps(obj)
        # a deferred container key that cannot encode as UTF-8 fails in
        # the section pass with the same UnicodeEncodeError
        obj = {f"t{i}": {"x": i} for i in range(20)}
        obj["\ud800"] = {"x": 1}
        with self.assertRaises(UnicodeEncodeError):
            teptris.dumps(obj)

    def test_op_stream_spills_past_the_stack_buffer(self):
        # the small-document stack op buffer (512 B) grows to the heap
        # for larger documents without changing the output
        obj = {f"key{i:03d}": f"value-{i}-{'x' * 20}" for i in range(120)}
        obj["nested"] = {"a": list(range(40)),
                         "b": {"c": [{"d": i} for i in range(10)]}}
        out = teptris.dumps(obj)
        self.assertEqual(teptris.loads(out), obj)

    def test_dumps_native_call_shape(self):
        # dumps is the native function (METH_FASTCALL|METH_KEYWORDS):
        # positional and keyword forms match the Python signature
        self.assertEqual(teptris.dumps({"a": 1}), "a = 1\n")
        self.assertEqual(teptris.dumps(obj={"a": 1}), "a = 1\n")
        with self.assertRaises(TypeError) as cm:
            teptris.dumps()
        self.assertIn("missing 1 required positional argument", str(cm.exception))
        with self.assertRaises(TypeError) as cm:
            teptris.dumps({}, {})
        self.assertIn("takes 1 positional argument", str(cm.exception))
        with self.assertRaises(TypeError) as cm:
            teptris.dumps(foo=1)
        self.assertIn("unexpected keyword argument 'foo'", str(cm.exception))
        with self.assertRaises(TypeError) as cm:
            teptris.dumps({}, obj={})
        self.assertIn("multiple values for argument 'obj'", str(cm.exception))


class EngineVersion(unittest.TestCase):
    def test_returns_engine_string(self):
        v = teptris.engine_version()
        self.assertIsInstance(v, str)
        self.assertTrue(v)


class LoadsLazyBatch(unittest.TestCase):
    def test_parity_with_loads(self):
        docs = ["a = 1", "[t]\nb = 2", "x = 1979-05-27T07:32:00Z"]
        lazy = teptris.loads_lazy_batch(docs)
        eager = [teptris.loads(d) for d in docs]
        self.assertEqual([n.to_dict() for n in lazy], eager)
        self.assertIsNotNone(lazy[2].to_dict()["x"].tzinfo)

    def test_first_failure_raises_with_position(self):
        with self.assertRaises(teptris.TOMLDecodeError) as ctx:
            teptris.loads_lazy_batch(["a = 1", "bogus ="])
        self.assertGreater(ctx.exception.line, 0)

    def test_rejects_non_list(self):
        with self.assertRaises(TypeError):
            teptris.loads_lazy_batch("a = 1")


class DescriptorTests(unittest.TestCase):
    def schema(self):
        return {
            "children": [
                {"name": "name", "kind": "scalar"},
                {"name": "port", "kind": "scalar"},
                {"name": "hosts", "kind": "collection"},
                {"name": "when", "kind": "scalar"},
                {"name": "items", "kind": "nested", "plan": {
                    "children": [{"name": "id", "kind": "scalar"}]}},
                {"name": "extra", "kind": "raw"},
            ]
        }

    DOC = (
        'name = "svc"\n'
        "port = 8080\n"
        "unplanned = true\n"
        'hosts = ["a", "b"]\n'
        "when = 1979-05-27T07:32:00-07:00\n"
        "[[items]]\nid = 1\n"
        "[[items]]\nid = 2\n"
    )

    def test_planned_keys_only(self):
        d = teptris.Descriptor.build(self.schema())
        out = d.walk(self.DOC)
        self.assertEqual(out["name"], "svc")
        self.assertEqual(out["port"], 8080)
        self.assertEqual(out["hosts"], ["a", "b"])
        self.assertEqual([t["id"] for t in out["items"]], [1, 2])
        self.assertNotIn("unplanned", out)

    def test_absent_rows_read_none(self):
        d = teptris.Descriptor.build(self.schema())
        out = d.walk('name = "x"')
        self.assertEqual(out["name"], "x")
        self.assertIsNone(out["port"])
        self.assertIsNone(out["hosts"])
        self.assertIsNone(out["items"])

    def test_raw_row_keeps_subtree(self):
        d = teptris.Descriptor.build(self.schema())
        out = d.walk(self.DOC)
        self.assertIsNone(out["extra"])  # absent raw -> None
        out2 = d.walk(self.DOC + '[extra]\nkey = "v"\n')
        self.assertEqual(out2["extra"], {"key": "v"})

    def test_aware_datetime_mapping(self):
        d = teptris.Descriptor.build(self.schema())
        out = d.walk(self.DOC)
        self.assertIsNotNone(out["when"].tzinfo)
        self.assertEqual(out["when"].utcoffset(),
                         __import__("datetime").timedelta(hours=-7))

    def test_bad_document_raises_with_position(self):
        d = teptris.Descriptor.build(self.schema())
        with self.assertRaises(teptris.TOMLDecodeError) as ctx:
            d.walk("bogus =")
        self.assertGreater(ctx.exception.line, 0)


class StrictToml10(unittest.TestCase):
    def test_default_accepts_the_1_1_extensions(self):
        self.assertEqual(teptris.loads('s = "\\e"\n'), {"s": "\x1b"})
        self.assertEqual(teptris.loads('s = "\\x41"\n'), {"s": "A"})
        self.assertIsNotNone(teptris.loads("t = 07:32\n"))
        self.assertEqual(teptris.loads("x = { a = 1, }\n"), {"x": {"a": 1}})
        self.assertEqual(teptris.loads("x = { a = 1,\n  b = 2 }\n"),
                         {"x": {"a": 1, "b": 2}})

    def test_strict_rejects_the_1_1_extensions(self):
        cases = [
            's = "\\e"\n',
            's = "\\x41"\n',
            "t = 07:32\n",
            "x = { a = 1, }\n",
            "x = { a = 1,\n  b = 2 }\n",
        ]
        for src in cases:
            with self.assertRaises(teptris.TOMLDecodeError):
                teptris.loads(src, strict_toml_1_0=True)

    def test_strict_accepts_toml_1_0(self):
        doc = teptris.loads('a = 1\ns = "ok"\n[t]\nb = 2\n',
                            strict_toml_1_0=True)
        self.assertEqual(doc, {"a": 1, "s": "ok", "t": {"b": 2}})
