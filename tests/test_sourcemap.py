"""Source-map spans (teptris-py#194; engine teptris#250).

The retained document (loads_doc) exposes its byte-exact statement
spans: Doc.sourcemap() returns every statement in source order and
Doc.span(path) resolves a dotted path to its value bytes. Semantics
are owned by the engine's sourcemap suite; this file keeps the binding
shape honest."""

import unittest

import teptris


class SourceMapTest(unittest.TestCase):
    SRC = (
        "# header comment\n"
        'title = "demo"  # inline\n'
        "\n"
        "[owner]\n"
        "name = 'x'\n"
        'bio = """\n'
        "multi\n"
        'line"""\n'
        "[items]\n"
        "a.b = [1, 2,\n"
        "  3]\n"
        "[[tools]]\n"
        "x = { k = 1 }\n"
    )

    def test_statement_slices_are_byte_exact(self):
        spans = teptris.loads_doc(self.SRC).sourcemap()
        # (kind, statement text, key, value, line, column)
        want = [
            ("comment", "# header comment", None, None, 1, 1),
            ("keyvalue", 'title = "demo"', "title", '"demo"', 2, 1),
            ("comment", "# inline", None, None, 2, 17),
            ("table", "[owner]", "owner", None, 4, 1),
            ("keyvalue", "name = 'x'", "name", "'x'", 5, 1),
            ("keyvalue",
             'bio = """\nmulti\nline"""', "bio",
             '"""\nmulti\nline"""', 6, 1),
            ("table", "[items]", "items", None, 9, 1),
            ("keyvalue", "a.b = [1, 2,\n  3]", "a.b", "[1, 2,\n  3]", 10, 1),
            ("table_array", "[[tools]]", "tools", None, 12, 1),
            ("keyvalue", "x = { k = 1 }", "x", "{ k = 1 }", 13, 1),
        ]
        self.assertEqual(len(spans), len(want))
        prev_start = -1
        for i, (span, exp) in enumerate(zip(spans, want)):
            kind, text, key, value, line, column = exp
            with self.subTest(entry=i):
                self.assertIsInstance(span, teptris.Span)
                self.assertEqual(span.kind, kind)
                self.assertEqual(self.SRC[span.start:span.end], text)
                self.assertEqual(span.key, key)
                self.assertEqual(span.line, line)
                self.assertEqual(span.column, column)
                self.assertGreaterEqual(span.start, prev_start)
                prev_start = span.start
                self.assertEqual(span.keyvalue, kind == "keyvalue")
                if value is not None:
                    self.assertEqual(
                        self.SRC[span.value_start:span.value_end], value)
                    self.assertEqual(
                        self.SRC[span.key_start:span.key_end], key)
                else:
                    self.assertEqual(span.value_start, span.value_end)

    def test_spans_have_typed_fields(self):
        span = teptris.loads_doc("a = 1\n").sourcemap()[0]
        self.assertIsInstance(span.kind, str)
        for field in ("start", "end", "line", "column", "key_start",
                      "key_end", "value_start", "value_end"):
            self.assertIsInstance(getattr(span, field), int, field)
        # tuple protocol (NamedTuple): indexable and comparable
        self.assertEqual(span[0], "keyvalue")
        self.assertEqual(span.start, 0)
        self.assertEqual(span.end, 5)

    def test_find_round_trips_dotted_paths(self):
        src = (
            "top = 1\n"
            "[owner]\n"
            'name = "x"\n'
            "sub.deep = 2\n"
            "[items]\n"
            "count = 3\n"
            "[a.b]\n"
            "c = 4\n"
        )
        doc = teptris.loads_doc(src)
        cases = [
            ("top", "1"),
            ("owner.name", '"x"'),
            ("owner.sub.deep", "2"),
            ("items.count", "3"),
            ("a.b.c", "4"),
        ]
        for path, value in cases:
            with self.subTest(path=path):
                span = doc.span(path)
                self.assertIsInstance(span, tuple)
                self.assertEqual(len(span), 2)
                self.assertEqual(src[span[0]:span[1]], value)
        # not a statement of its own / absent / empty path
        self.assertIsNone(doc.span("owner.deep"))
        self.assertIsNone(doc.span("missing"))
        self.assertIsNone(doc.span(""))

    def test_crlf_and_quoted_keys(self):
        src = 'a = 1\r\n["t.1"]\r\n"k" = \'v\'\r\n# c\r\n'
        doc = teptris.loads_doc(src)
        spans = doc.sourcemap()
        self.assertEqual(len(spans), 4)
        self.assertEqual(src[spans[0].start:spans[0].end], "a = 1")
        self.assertEqual(spans[0].line, 1)

        self.assertEqual(spans[1].kind, "table")
        self.assertEqual(src[spans[1].start:spans[1].end], '["t.1"]')
        self.assertEqual(spans[1].key, '"t.1"')
        self.assertEqual(spans[1].line, 2)

        self.assertEqual(spans[2].kind, "keyvalue")
        self.assertEqual(src[spans[2].start:spans[2].end], '"k" = \'v\'')
        self.assertEqual(spans[2].key, '"k"')
        self.assertEqual(src[spans[2].value_start:spans[2].value_end], "'v'")
        self.assertEqual(spans[2].line, 3)
        self.assertEqual(spans[2].column, 1)

        self.assertEqual(spans[3].kind, "comment")
        self.assertEqual(src[spans[3].start:spans[3].end], "# c")
        self.assertEqual(spans[3].line, 4)
        self.assertIsNone(spans[3].key)

        # the section path is matched textually, as in teptris.edit
        span = doc.span('"t.1".k')
        self.assertEqual(src[span[0]:span[1]], "'v'")

    def test_offsets_are_utf8_byte_offsets(self):
        src = '"é" = 1\ny = 2\n'
        raw = src.encode("utf-8")
        spans = teptris.loads_doc(src).sourcemap()
        self.assertEqual(len(spans), 2)
        self.assertEqual(spans[1].key, "y")
        self.assertEqual(spans[1].start, len('"é" = 1\n'.encode()))
        self.assertEqual(raw[spans[1].start:spans[1].end], b"y = 2")

    def test_empty_document_has_no_spans(self):
        self.assertEqual(teptris.loads_doc("").sourcemap(), [])
        self.assertEqual(teptris.loads_doc("# only a comment\n").sourcemap()[0]
                         .kind, "comment")

    def test_doc_still_round_trips(self):
        src = "# c\na = 1\n"
        doc = teptris.loads_doc(src)
        self.assertEqual(teptris.dumps_doc(doc), "a = 1\n")
        self.assertEqual(doc.sourcemap()[0].kind, "comment")


if __name__ == "__main__":
    unittest.main()
