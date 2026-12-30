"""Engine path lookup: Doc.get(path), Doc.span(path) and the CST mutator
addressing (teptris-py#200; engine teptris#259).

One path grammar serves every Doc path argument: bare, basic-quoted
(escapes decoded) and literal-quoted key components, 0-based decimal
indices on arrays (arrays of tables included), whitespace around
components and dots ignored, "" = the root. Semantics are owned by the
engine's lookup suite; this file keeps the Python surface honest."""

import datetime as dt
import unittest

import teptris
import teptris.document as document_module

SRC = (
    'title = "demo"\n'
    '"quoted.key" = 1\n'
    "'lit.key' = 2\n"
    '"esc\\tape" = 3\n'
    '"uni\\u00e9" = 4\n'
    '"x\\x41" = 5\n'
    '"a.b".c = 6\n'
    '"" = 7\n'
    "when = 1979-05-27T07:32:00Z\n"
    "local_when = 1979-05-27T07:32:00\n"
    "day = 1979-05-27\n"
    "tm = 07:32:00\n"
    "frac = 1.5\n"
    "flag = true\n"
    "\n"
    "[owner]\n"
    'name = "x"\n'
    "plain = [10, 20, 30]\n"
    "nested = { k = 1, arr = [4, 5] }\n"
    "\n"
    "[owner.sub]\n"
    "deep = 7\n"
    "\n"
    "[tables]\n"
    '0 = "zero"\n'
    '01 = "oh-one"\n'
    '-1 = "neg"\n'
    "\n"
    "[[items]]\n"
    'sku = "A"\n'
    'tags = ["x", "y"]\n'
    "meta = { weight = 1 }\n"
    "\n"
    "[[items]]\n"
    'sku = "B"\n'
    'tags = ["z"]\n'
    "meta = { weight = 2 }\n"
)


class DocGetTest(unittest.TestCase):
    def setUp(self):
        self.doc = teptris.loads_doc(SRC)
        self.full = teptris.loads(SRC)

    def test_materializes_exactly_like_loads(self):
        self.assertEqual(self.doc.get(""), self.full)
        self.assertEqual(self.doc.get("   "), self.full)
        self.assertEqual(self.doc.get("title"), self.full["title"])
        self.assertEqual(self.doc.get("owner"), self.full["owner"])
        self.assertEqual(self.doc.get("items"), self.full["items"])
        self.assertEqual(self.doc.get("owner.nested"),
                         {"k": 1, "arr": [4, 5]})
        self.assertIsInstance(self.doc.get("owner"), dict)
        self.assertIsInstance(self.doc.get("owner.plain"), list)
        self.assertIsInstance(self.doc.get("title"), str)
        self.assertIsInstance(self.doc.get("frac"), float)
        self.assertIsInstance(self.doc.get("flag"), bool)
        self.assertIs(self.doc.get("flag"), True)
        self.assertEqual(self.doc.get("owner.plain.0"), 10)
        self.assertEqual(self.doc.get("owner.sub.deep"), 7)

    def test_datetime_value_shapes(self):
        self.assertEqual(self.doc.get("when"),
                         dt.datetime(1979, 5, 27, 7, 32,
                                     tzinfo=dt.timezone.utc))
        self.assertEqual(self.doc.get("local_when"),
                         dt.datetime(1979, 5, 27, 7, 32))
        self.assertIsNone(self.doc.get("local_when").tzinfo)
        self.assertEqual(self.doc.get("day"), dt.date(1979, 5, 27))
        self.assertEqual(self.doc.get("tm"), dt.time(7, 32))
        self.assertIsInstance(self.doc.get("day"), dt.date)
        self.assertNotIsInstance(self.doc.get("day"), dt.datetime)
        self.assertIsInstance(self.doc.get("tm"), dt.time)

    def test_quoted_and_escaped_key_components(self):
        cases = [
            ('"quoted.key"', 1),
            ("'quoted.key'", 1),
            ("'lit.key'", 2),
            ('"esc\\tape"', 3),
            ("'esc\tape'", 3),
            ('"uni\\u00e9"', 4),
            ('"uni\u00e9"', 4),
            ("'uni\u00e9'", 4),
            ('"x\\x41"', 5),
            ('"a.b".c', 6),
            ('"a.b" . c', 6),
            ('""', 7),
            ("''", 7),
            ('"title"', "demo"),
            ("'title'", "demo"),
        ]
        for path, want in cases:
            with self.subTest(path=path):
                self.assertEqual(self.doc.get(path), want)

    def test_array_indices_and_arrays_of_tables(self):
        cases = [
            ("owner.plain.0", 10),
            ("owner.plain.1", 20),
            ("owner.plain.2", 30),
            ("owner.plain.01", 20),
            ("owner.nested.arr.1", 5),
            ("items.0", self.full["items"][0]),
            ("items.1.sku", "B"),
            ("items.0.tags.1", "y"),
            ("items.1.tags.0", "z"),
            ("items.0.meta.weight", 1),
            ("items.1.meta.weight", 2),
            ("tables.0", "zero"),
            ("tables.01", "oh-one"),
            ("tables.-1", "neg"),
        ]
        for path, want in cases:
            with self.subTest(path=path):
                self.assertEqual(self.doc.get(path), want)

    def test_whitespace_around_components_and_dots_is_ignored(self):
        self.assertEqual(self.doc.get("owner.name"), "x")
        self.assertEqual(self.doc.get("  owner.name  "), "x")
        self.assertEqual(self.doc.get("owner . sub . deep"), 7)
        self.assertEqual(self.doc.get("\towner\t.\tplain\t.\t1\t"), 20)

    def test_unresolved_paths_return_none(self):
        cases = [
            "missing",
            "owner.missing",
            "quoted.key",                 # unquoted dot splits -> absent
            "owner.plain.3",
            "owner.plain.99999999999999999999999999",
            "owner.plain.x",
            "owner.plain.-1",
            "items.sku",
            'items."0".sku',
            "items.2.sku",
            "title.0",
            "owner.name.0",
            "owner.plain.0.x",
            '"nope\\e"',                  # well-formed: simply absent
            '"nope\\x41"',
        ]
        for path in cases:
            with self.subTest(path=path):
                self.assertIsNone(self.doc.get(path))

    def test_malformed_paths_raise_value_error(self):
        bad = [
            "title.",
            ".title",
            "owner..name",
            "owner . . name",
            '"title',
            "'title",
            '"a\\q"',
            '"a\\uD800"',
            '"a\\u12"',
            '"a\\U00110000"',
            '"a\\x4"',
            "owner name",
            '"a"b',
            'a"b"',
            "+x",
            "a+b",
            "@",
            "owner.plain.0#c",
            '"a\nb"',
            "'a\nb'",
            "a\x00b",
        ]
        for path in bad:
            with self.subTest(path=path), self.assertRaises(ValueError):
                self.doc.get(path)

    def test_non_string_path_raises_type_error(self):
        for bad in (1, None, b"title", ["title"]):
            with self.subTest(bad=bad), self.assertRaises(TypeError):
                self.doc.get(bad)

    def test_get_reflects_cst_mutations(self):
        doc = teptris.loads_doc("a = 1\n[t]\nx = 2\narr = [1, 2]\n")
        doc.set_value("a", "5")
        self.assertEqual(doc.get("a"), 5)
        doc.table_set("t", "y", "'v'")
        self.assertEqual(doc.get("t.y"), "v")
        doc.table_remove("t", "x")
        self.assertIsNone(doc.get("t.x"))
        doc.array_append("t.arr", "3")
        self.assertEqual(doc.get("t.arr"), [1, 2, 3])
        doc.rename_key("t", "y", "z")
        self.assertEqual(doc.get("t.z"), "v")
        self.assertIsNone(doc.get("t.y"))
        doc.remove_table("t")
        self.assertIsNone(doc.get("t"))

    def test_host_path_parser_is_gone(self):
        # the path grammar is engine-owned (teptris#259): no host splitter
        self.assertFalse(hasattr(document_module, "_parse_path"))


class DocSpanLookupTest(unittest.TestCase):
    SRC = (
        "# header\n"
        'title = "demo"\n'
        "[sec]\n"
        "k = 'v'\n"
        "[sec.sub]\n"
        "deep = 1\n"
        "arr = [1, 2]\n"
        "[[items]]\n"
        'sku = "A"\n'
        "[[items]]\n"
        'sku = "B"\n'
    )

    def setUp(self):
        self.doc = teptris.loads_doc(self.SRC)

    def assertSpan(self, path, want):
        span = self.doc.span(path)
        self.assertIsNotNone(span, path)
        self.assertEqual(self.SRC[span[0]:span[1]], want, path)

    def test_keyvalue_values_headers_and_array_indices(self):
        self.assertSpan("title", '"demo"')
        self.assertSpan("sec", "[sec]")
        self.assertSpan("sec.k", "'v'")
        self.assertSpan("sec.sub", "[sec.sub]")
        self.assertSpan("sec.sub.deep", "1")
        self.assertSpan("sec.sub.arr", "[1, 2]")
        # arrays of tables: the element header and its key values
        self.assertSpan("items.0", "[[items]]")
        self.assertSpan("items.0.sku", '"A"')
        self.assertSpan("items.1.sku", '"B"')
        second = self.doc.span("items.1")
        self.assertEqual(self.SRC[second[0]:second[1]], "[[items]]")
        self.assertGreater(second[0], self.doc.span("items.0")[0])

    def test_quoted_key_paths(self):
        src = '["t.1"]\n"k" = \'v\'\n'
        doc = teptris.loads_doc(src)
        span = doc.span('"t.1".k')
        self.assertEqual(src[span[0]:span[1]], "'v'")
        span = doc.span('"t.1"')
        self.assertEqual(src[span[0]:span[1]], '["t.1"]')

    def test_nodes_without_their_own_statement_return_none(self):
        # root, implicit tables, plain-array elements
        self.assertIsNone(self.doc.span(""))
        self.assertIsNone(self.doc.span("missing"))
        self.assertIsNone(self.doc.span("sec.sub.arr.0"))
        doc = teptris.loads_doc("[a.b]\nc = 1\n")
        self.assertIsNone(doc.span("a"))

    def test_malformed_path_raises_value_error(self):
        for bad in ("sec..k", "sec.", ".sec", '"unterminated'):
            with self.subTest(path=bad), self.assertRaises(ValueError):
                self.doc.span(bad)
        with self.assertRaises(TypeError):
            self.doc.span(1)


class MutatorPathGrammarTest(unittest.TestCase):
    def test_escaped_and_unicode_key_paths(self):
        doc = teptris.loads_doc(
            '"esc\\tape" = 1\n'
            '"uni\\u00e9" = 2\n'
        )
        doc.set_value('"esc\\tape"', "10")
        doc.set_value("'uni\u00e9'", "20")
        self.assertEqual(doc.emit_preserving(),
                         '"esc\\tape" = 10\n"uni\\u00e9" = 20\n')

    def test_array_index_paths(self):
        src = ("arr = [1, 2]\n[[items]]\nsku = 'A'\n[[items]]\nsku = 'B'\n")
        doc = teptris.loads_doc(src)
        doc.set_value("items.1.sku", "'Z'")
        self.assertEqual(doc.emit_preserving(),
                         "arr = [1, 2]\n[[items]]\nsku = 'A'\n"
                         "[[items]]\nsku = 'Z'\n")
        doc.set_value("arr.0", "9")
        self.assertEqual(doc.emit_preserving(),
                         "arr = [9, 2]\n[[items]]\nsku = 'A'\n"
                         "[[items]]\nsku = 'Z'\n")

    def test_table_ops_with_quoted_paths(self):
        doc = teptris.loads_doc('["t.1"]\n"k" = 1\n')
        doc.table_set('"t.1"', "new", "2")
        doc.table_remove('"t.1"', "k")
        self.assertEqual(doc.emit_preserving(),
                         '["t.1"]\nnew = 2\n')

    def test_table_remove_and_array_append_by_index(self):
        doc = teptris.loads_doc(
            "[[items]]\nsku = 'A'\nnum = 1\n[[items]]\nsku = 'B'\n"
        )
        doc.table_remove("items.0", "num")
        self.assertEqual(doc.emit_preserving(),
                         "[[items]]\nsku = 'A'\n[[items]]\nsku = 'B'\n")
        doc2 = teptris.loads_doc("[[items]]\narr = [1]\n")
        doc2.array_append("items.0.arr", "2")
        self.assertEqual(doc2.emit_preserving(),
                         "[[items]]\narr = [1, 2]\n")

    def test_mutator_path_errors(self):
        doc = teptris.loads_doc("[t]\nx = 1\n")
        calls = [
            lambda: doc.set_value("t..x", "1"),
            lambda: doc.set_value("t.missing", "1"),
            lambda: doc.table_set("t.", "k", "1"),
            lambda: doc.table_set("missing", "k", "1"),
            lambda: doc.table_remove('"unterminated', "x"),
            lambda: doc.table_remove("t.missing", "x"),
            lambda: doc.array_append("t.x.0", "1"),
            lambda: doc.rename_key("t..x", "x", "y"),
            lambda: doc.rename_key("missing", "x", "y"),
            lambda: doc.remove_table("t..x"),
            lambda: doc.remove_table("missing"),
        ]
        for i, call in enumerate(calls):
            with self.subTest(call=i), self.assertRaises(ValueError):
                call()
        for call in (
            lambda: doc.set_value(1, "1"),
            lambda: doc.table_set(None, "k", "1"),
            lambda: doc.table_remove(b"t", "x"),
            lambda: doc.array_append(["t"], "1"),
            lambda: doc.rename_key(1, "x", "y"),
            lambda: doc.remove_table(None),
        ):
            with self.subTest(call=call), self.assertRaises(TypeError):
                call()
        self.assertEqual(doc.emit_preserving(), "[t]\nx = 1\n")


if __name__ == "__main__":
    unittest.main()
