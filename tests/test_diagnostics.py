"""Multi-error diagnostics (teptris-py#195; engine teptris#249).

teptris.validate(toml) runs the engine's statement-level recovery pass
and returns every confirmed error in source order as Diagnostic objects;
an empty list means the document is valid. loads() keeps raising the
first error as TOMLDecodeError - the first diagnostic is that error."""

import unittest

import teptris

# engine status codes (teptris/teptris.h)
ERR_SYNTAX = 2
ERR_SEMANTIC = 3


class DiagnosticsTest(unittest.TestCase):
    def test_independent_errors_in_source_order(self):
        src = (
            "ok1 = 1\n"
            "x1 =\n"
            "ok2 = 2\n"
            'x2 = "unterminated\n'
            "ok3 = 3\n"
            "[bad\n"
            "ok4 = 4\n"
            "x4 = @\n"
            "ok5 = 5\n"
            "x5 = 1 1\n"
        )
        diags = teptris.validate(src)
        self.assertEqual(len(diags), 5)
        self.assertEqual([d.line for d in diags], [2, 4, 6, 8, 10])
        prev_offset = 0
        for i, d in enumerate(diags):
            with self.subTest(diag=i):
                self.assertIsInstance(d, teptris.Diagnostic)
                self.assertNotEqual(d.status, 0)
                self.assertGreaterEqual(d.column, 1)
                self.assertIsInstance(d.message, str)
                self.assertGreater(len(d.message), 0)
                self.assertIsInstance(d.span, tuple)
                self.assertEqual(len(d.span), 2)
                self.assertGreaterEqual(d.span[0], prev_offset)
                prev_offset = d.span[0]

    def test_ten_independent_errors_yield_ten(self):
        src = "".join(
            f"ok{i} = {i}\nbad{i} =\n" for i in range(10)
        )
        diags = teptris.validate(src)
        self.assertEqual(len(diags), 10)
        self.assertEqual([d.line for d in diags],
                         [2 * i + 2 for i in range(10)])

    def test_valid_document_yields_none(self):
        src = (
            "# comment\n"
            'title = "demo"\n'
            "nums = [1, 2, 3]\n"
            'bio = """\n'
            "multi\n"
            'line"""\n'
            "[owner]\n"
            "name = 'x'\n"
        )
        self.assertEqual(teptris.validate(src), [])
        self.assertEqual(teptris.validate(b"a = 1\n"), [])
        self.assertEqual(teptris.validate(""), [])

    def test_first_error_matches_default_parse(self):
        src = (
            "a = 1\n"
            "b = [1, 2\n"
            "c = 3\n"
            "d = @\n"
        )
        with self.assertRaises(teptris.TOMLDecodeError) as cm:
            teptris.loads(src)
        err = cm.exception

        diags = teptris.validate(src)
        self.assertGreaterEqual(len(diags), 1)
        first = diags[0]
        self.assertEqual(first.status, ERR_SYNTAX)
        self.assertEqual(first.line, err.line)
        self.assertEqual(first.column, err.column)
        self.assertEqual(first.span, err.span)
        self.assertEqual(first.message, str(err))

    def test_semantic_errors_are_collected(self):
        src = (
            "a = 1\n"
            "a = 2\n"
            "bad =\n"
            "c = 3\n"
        )
        diags = teptris.validate(src)
        self.assertEqual(len(diags), 2)
        self.assertEqual(diags[0].status, ERR_SEMANTIC)
        self.assertEqual(diags[0].line, 2)
        self.assertEqual(diags[1].status, ERR_SYNTAX)
        self.assertEqual(diags[1].line, 3)

    def test_broken_statement_yields_one_diagnostic(self):
        src = (
            "a = [1, 2,\n"
            "     @,\n"
            "     3]\n"
            "b = 4\n"
        )
        diags = teptris.validate(src)
        self.assertEqual(len(diags), 1)
        self.assertEqual(diags[0].line, 2)

    def test_span_offsets_are_byte_offsets(self):
        # the error sits after a multibyte string: the span is the UTF-8
        # byte offset (21), not the str index (20)
        prefix = 'name = "héllo"\nbad ='
        src = prefix + "\n"
        diags = teptris.validate(src)
        self.assertEqual(len(diags), 1)
        self.assertEqual(diags[0].line, 2)
        self.assertEqual(diags[0].span, (len(prefix.encode("utf-8")),) * 2)
        self.assertEqual(len(prefix), 20)
        self.assertEqual(len(prefix.encode("utf-8")), 21)

    def test_rejects_non_string_input(self):
        for bad in (123, None, ["a = 1"]):
            with self.subTest(bad=bad), self.assertRaises(TypeError):
                teptris.validate(bad)

    def test_loads_still_raises_first_error(self):
        src = "a = 1\nb =\n"
        first = teptris.validate(src)[0]
        for fn in (teptris.loads, teptris.loads_doc):
            with self.subTest(fn=fn.__name__):
                with self.assertRaises(teptris.TOMLDecodeError) as cm:
                    fn(src)
                err = cm.exception
                self.assertEqual(err.line, first.line)
                self.assertEqual(err.column, first.column)
                self.assertEqual(err.span, first.span)
                self.assertEqual(str(err), first.message)


class StrictValidateTest(unittest.TestCase):
    """teptris-py#200 — validate(strict_toml_1_0=True) routes the
    TOML 1.1-legalized constructs to the strict TOML 1.0 grammar."""

    def test_default_accepts_the_1_1_extensions(self):
        for src in (
            's = "\\e"\n',
            's = "\\x41"\n',
            "t = 07:32\n",
            "x = { a = 1, }\n",
            "x = { a = 1,\n  b = 2 }\n",
            "x = { a = 1 # c\n}\n",
        ):
            with self.subTest(src=src):
                self.assertEqual(teptris.validate(src), [])

    def test_strict_reports_the_1_1_extensions(self):
        for src in (
            's = "\\e"\n',
            's = "\\x41"\n',
            "t = 07:32\n",
            "x = { a = 1, }\n",
            "x = { a = 1,\n  b = 2 }\n",
            "x = { a = 1 # c\n}\n",
        ):
            with self.subTest(src=src):
                diags = teptris.validate(src, strict_toml_1_0=True)
                self.assertEqual(len(diags), 1)
                self.assertIsInstance(diags[0], teptris.Diagnostic)
                self.assertEqual(diags[0].status, ERR_SYNTAX)
                self.assertGreater(len(diags[0].message), 0)

    def test_strict_accepts_toml_1_0(self):
        src = 'a = 1\ns = "ok"\n[t]\nb = 2\n'
        self.assertEqual(teptris.validate(src, strict_toml_1_0=True), [])
        self.assertEqual(teptris.validate(src.encode("utf-8"),
                                          strict_toml_1_0=True), [])
        self.assertEqual(teptris.validate(bytearray(src.encode("utf-8")),
                                          strict_toml_1_0=True), [])

    def test_strict_first_diagnostic_matches_strict_loads(self):
        src = 'a = 1\ns = "\\e"\n'
        diags = teptris.validate(src, strict_toml_1_0=True)
        self.assertGreaterEqual(len(diags), 1)
        with self.assertRaises(teptris.TOMLDecodeError) as cm:
            teptris.loads(src, strict_toml_1_0=True)
        err = cm.exception
        first = diags[0]
        self.assertEqual(first.status, ERR_SYNTAX)
        self.assertEqual(first.line, err.line)
        self.assertEqual(first.column, err.column)
        self.assertEqual(first.span, err.span)
        self.assertEqual(first.message, str(err))

    def test_strict_collects_multiple_errors(self):
        src = 'a = "\\e"\nb = 07:32\nc =\n'
        diags = teptris.validate(src, strict_toml_1_0=True)
        self.assertEqual([d.line for d in diags], [1, 2, 3])
        # the same document is clean in the default TOML 1.1 mode except
        # for the genuine syntax error on line 3
        default = teptris.validate(src)
        self.assertEqual([d.line for d in default], [3])

    def test_strict_flag_is_keyword_only(self):
        with self.assertRaises(TypeError):
            teptris.validate("a = 1\n", True)  # type: ignore[misc]

    def test_strict_rejects_non_string_input(self):
        for bad in (123, None, ["a = 1"]):
            with self.subTest(bad=bad), self.assertRaises(TypeError):
                teptris.validate(bad, strict_toml_1_0=True)


if __name__ == "__main__":
    unittest.main()
