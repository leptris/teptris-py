"""The CST format-preserving edit face (teptris-py#196; engine teptris#252).

loads_doc() returns a retained document whose CST mutators splice the
source bytes: set_value / table_set / table_remove / array_append, then
emit_preserving() writes the original bytes back for everything not
touched (comments, blank lines, spacing, CRLF endings). Semantics are
owned by the engine's CST suite; this file mirrors its cases through
the Python surface."""

import unittest

import teptris

KITCHEN_SINK = (
    "# top comment\n"
    "\n"
    'title = "demo"   # trailing\n'
    "  indented = 1\n"
    "\n"
    "# before header\n"
    "[owner]  # header comment\n"
    "name = 'x'\n"
    'bio = """\n'
    "line one\n"
    "\n"
    'line two"""  # after multiline\n'
    "[items]\n"
    "nums = [ 1, 2, # array comment\n"
    "  3,\n"
    "]\n"
    "nested = { a = 1,   b = [ 1, { c = 2 } ] }\n"
    "[[tools]]\n"
    "x = { k = 1 }  # inline\n"
    "\n"
    "[[tools]]\n"
    "x = { k = 2 }\n"
    "\n"
    "# tail comment\n"
)


class CstRoundTripTest(unittest.TestCase):
    def test_round_trip_is_byte_identical(self):
        doc = teptris.loads_doc(KITCHEN_SINK)
        self.assertEqual(doc.emit_preserving(), KITCHEN_SINK)
        # idempotent
        self.assertEqual(doc.emit_preserving(), KITCHEN_SINK)

    def test_crlf_and_missing_final_newline_round_trip(self):
        crlf = "# c\r\na = 1  # t\r\n\r\n[t]\r\nb = 2\r\n"
        self.assertEqual(teptris.loads_doc(crlf).emit_preserving(), crlf)
        no_nl = "a = 1\n[t]\nb = 2"
        self.assertEqual(teptris.loads_doc(no_nl).emit_preserving(), no_nl)

    def test_emit_preserving_alias(self):
        doc = teptris.loads_doc("# k\na = 1\n")
        doc.set_value("a", "2")
        self.assertEqual(teptris.dumps_doc_preserving(doc),
                         doc.emit_preserving())


class CstSetValueTest(unittest.TestCase):
    def test_replaced_value_keeps_the_lines_other_bytes(self):
        src = ('# header\n'
               'version = "1.2.3"   # trailing\n'
               'port = 8080\n')
        doc = teptris.loads_doc(src)
        doc.set_value("version", '"2.0.0"')
        doc.set_value("port", '"eighty"')
        self.assertEqual(doc.emit_preserving(),
                         "# header\n"
                         "version = '2.0.0'   # trailing\n"
                         "port = 'eighty'\n")
        # the DOM moved with the bytes
        self.assertEqual(teptris.loads(teptris.dumps_doc(doc)),
                         {"version": "2.0.0", "port": "eighty"})

    def test_replaced_value_inside_sections_and_dotted_keys(self):
        src = "[t]\nx = 1  # keep\n[t.sub]\ny = 'a'\n[d]\na.b = 1\n"
        doc = teptris.loads_doc(src)
        doc.set_value("t.x", "2")
        doc.set_value("t.sub.y", "'zz'")
        doc.set_value("d.a.b", "5")
        self.assertEqual(doc.emit_preserving(),
                         "[t]\nx = 2  # keep\n[t.sub]\ny = 'zz'\n[d]\na.b = 5\n")

    def test_multiline_and_inline_collection_targets(self):
        doc = teptris.loads_doc('m = """\nline one\nline two\n"""  # keep\nz = 9\n')
        doc.set_value("m", '"new"')
        self.assertEqual(doc.emit_preserving(), "m = 'new'  # keep\nz = 9\n")

        doc2 = teptris.loads_doc('t = {a = 1, b = "x"}  # c\nz = 0\n')
        doc2.set_value("t", '{a = 2, b = "y"}')
        self.assertEqual(doc2.emit_preserving(),
                         "t = {a = 2, b = 'y'}  # c\nz = 0\n")

        doc3 = teptris.loads_doc("arr = [\n  1,\n  2,\n]\nz = 0\n")
        doc3.set_value("arr", "[3, 4]")
        self.assertEqual(doc3.emit_preserving(), "arr = [3, 4]\nz = 0\n")

    def test_edit_inside_an_inline_table_reemits_the_value(self):
        doc = teptris.loads_doc("t = { a = 1, b = 2 }  # keep\nz = 0\n")
        doc.set_value("t.a", "9")
        self.assertEqual(doc.emit_preserving(),
                         "t = {a = 9, b = 2}  # keep\nz = 0\n")

        # two levels down: an inline table inside an array
        doc2 = teptris.loads_doc("t = [ {x = 1}, {x = 2} ]\nz = 0\n")
        doc2.set_value("t.1.x", "7")
        self.assertEqual(doc2.emit_preserving(), "t = [{x = 1}, {x = 7}]\nz = 0\n")


class CstTableOpsTest(unittest.TestCase):
    def test_inserted_keys_land_after_the_owners_last_statement(self):
        src = "# hdr\na = 1\n\n[t]\nx = 1\n\n# between\n[u]\n\n[v]\n"
        doc = teptris.loads_doc(src)
        # root: after its last own statement
        doc.table_set("", "b", "2")
        # [t]: after x
        doc.table_set("t", "y", "'s'")
        # [v]: no statement of its own — right after the header
        doc.table_set("v", "k", "{inner = true}")
        self.assertEqual(doc.emit_preserving(),
                         "# hdr\n"
                         "a = 1\n"
                         "b = 2\n"
                         "\n"
                         "[t]\n"
                         "x = 1\n"
                         "y = 's'\n"
                         "\n"
                         "# between\n"
                         "[u]\n"
                         "\n"
                         "[v]\n"
                         "k = {inner = true}\n")

    def test_inserted_key_anchors(self):
        # root without a statement: before the first header
        doc = teptris.loads_doc("# c\n[t]\nx = 1\n")
        doc.table_set("", "r", "1")
        self.assertEqual(doc.emit_preserving(), "# c\nr = 1\n[t]\nx = 1\n")

        # dotted key: the fresh line repeats the written prefix
        doc = teptris.loads_doc("[d]\na.b = 1\n\n[z]\n")
        doc.table_set("d.a", "c", "2")
        self.assertEqual(doc.emit_preserving(), "[d]\na.b = 1\na.c = 2\n\n[z]\n")

        # a quoted key is spelled quoted; a bare one bare
        doc = teptris.loads_doc("[t]\nx = 1\n")
        doc.table_set("t", "my key", "1")
        doc.table_set("t", "plain", "'v'")
        self.assertEqual(doc.emit_preserving(),
                         "[t]\nx = 1\n'my key' = 1\nplain = 'v'\n")

        # the last [[element]] of an array of tables
        doc = teptris.loads_doc("[[items]]\nx = 1\n[[items]]\nx = 2\n")
        doc.table_set("items.1", "y", "3")
        self.assertEqual(doc.emit_preserving(),
                         "[[items]]\nx = 1\n[[items]]\nx = 2\ny = 3\n")

        # a source without its final newline gets one before the new line
        doc = teptris.loads_doc("a = 1")
        doc.table_set("", "b", "2")
        self.assertEqual(doc.emit_preserving(), "a = 1\nb = 2\n")

        # CRLF documents keep CRLF on the fresh lines
        doc = teptris.loads_doc("a = 1\r\n[t]\r\n")
        doc.table_set("", "b", "2")
        doc.table_set("t", "k", "3")
        self.assertEqual(doc.emit_preserving(),
                         "a = 1\r\nb = 2\r\n[t]\r\nk = 3\r\n")

        # replacing through the table setter hits the existing statement
        doc = teptris.loads_doc("a = 1  # c\n")
        doc.table_set("", "a", "2")
        self.assertEqual(doc.emit_preserving(), "a = 2  # c\n")

    def test_removed_key_drops_exactly_its_line(self):
        src = "# before\na = 1  # trailing\n\nb = 2\nc = 3\n"
        doc = teptris.loads_doc(src)
        doc.table_remove("", "b")
        self.assertEqual(doc.emit_preserving(),
                         "# before\na = 1  # trailing\n\nc = 3\n")

        # an inline member: the whole value re-emits
        doc2 = teptris.loads_doc("t = { a = 1, b = 2 }\nz = 0\n")
        doc2.table_remove("t", "a")
        self.assertEqual(doc2.emit_preserving(), "t = {b = 2}\nz = 0\n")

        # a dotted key line
        doc3 = teptris.loads_doc("[d]\na.b = 1\nz = 0\n")
        doc3.table_remove("d.a", "b")
        self.assertEqual(doc3.emit_preserving(), "[d]\nz = 0\n")

        # a removed last statement and an inserted key: the new line takes
        # the removed one's place
        doc4 = teptris.loads_doc("a = 1\nb = 2\n")
        doc4.table_remove("", "b")
        doc4.table_set("", "c", "3")
        self.assertEqual(doc4.emit_preserving(), "a = 1\nc = 3\n")

    def test_appended_array_element(self):
        doc = teptris.loads_doc("arr = [1, 2]  # keep\nz = 0\n")
        doc.array_append("arr", "3")
        self.assertEqual(doc.emit_preserving(),
                         "arr = [1, 2, 3]  # keep\nz = 0\n")

        # a multi-line array is re-emitted wholesale
        doc2 = teptris.loads_doc("arr = [\n  1, # one\n  2,\n]\n")
        doc2.array_append("arr", "'x'")
        self.assertEqual(doc2.emit_preserving(), "arr = [1, 2, 'x']\n")

    def test_mutation_order_does_not_depend_on_an_earlier_emit(self):
        # removal is the first call on the handle: the CST is attached
        # before the statement link can break (loads_doc parses without
        # the engine's CST flag; the build is paid once, on first edit)
        doc = teptris.loads_doc("a = 1\nb = 2\n")
        doc.table_remove("", "a")
        self.assertEqual(doc.emit_preserving(), "b = 2\n")

        # reads through the source map first do not change that
        doc2 = teptris.loads_doc("a = 1  # c\nb = 2\n")
        self.assertEqual(doc2.span("a"), (4, 5))
        self.assertEqual(len(doc2.sourcemap()), 3)
        doc2.table_remove("", "a")
        self.assertEqual(doc2.emit_preserving(), "b = 2\n")

        # an inserted fresh key that is then removed leaves no trace
        doc3 = teptris.loads_doc("a = 1\n")
        doc3.table_set("", "b", "2")
        doc3.table_remove("", "b")
        self.assertEqual(doc3.emit_preserving(), "a = 1\n")

        # a replaced value that is then removed drops its line
        doc4 = teptris.loads_doc("a = 1  # c\nb = 2\n")
        doc4.set_value("a", "9")
        doc4.table_remove("", "a")
        self.assertEqual(doc4.emit_preserving(), "b = 2\n")

        # several removals in a row, interleaved with inserts
        doc5 = teptris.loads_doc("[t]\na = 1\nb = 2\nc = 3\n")
        doc5.table_remove("t", "a")
        doc5.table_set("t", "d", "4")
        doc5.table_remove("t", "c")
        self.assertEqual(doc5.emit_preserving(), "[t]\nb = 2\nd = 4\n")

    def test_preserved_output_parses_to_the_mutated_dom(self):
        src = "# hdr\na = 1  # c\n\n[t]\nx = { k = 1 }\narr = [1, 2]\n"
        doc = teptris.loads_doc(src)
        doc.set_value("a", '"s"')
        doc.set_value("t.x.k", "9")
        doc.array_append("t.arr", "3")
        doc.table_set("t", "new", "'v'")
        preserved = doc.emit_preserving()
        self.assertEqual(preserved,
                         "# hdr\n"
                         "a = 's'  # c\n"
                         "\n"
                         "[t]\n"
                         "x = {k = 9}\n"
                         "arr = [1, 2, 3]\n"
                         "new = 'v'\n")
        # semantic identity: parse(preserved) == mutated DOM
        self.assertEqual(teptris.loads(preserved),
                         teptris.loads(teptris.dumps_doc(doc)))
        # the canonical emitter sees the mutated DOM; emit_preserving is
        # idempotent
        self.assertEqual(doc.emit_preserving(), preserved)


class CstPathTest(unittest.TestCase):
    def test_quoted_components(self):
        src = '["t.1"]\n"k" = \'v\'\n'
        doc = teptris.loads_doc(src)
        doc.set_value('"t.1"."k"', "'w'")
        self.assertEqual(doc.emit_preserving(), '["t.1"]\n"k" = \'w\'\n')

        # literal-quoted components are taken verbatim too
        doc2 = teptris.loads_doc(src)
        doc2.set_value("'t.1'.'k'", "'w'")
        self.assertEqual(doc2.emit_preserving(), '["t.1"]\n"k" = \'w\'\n')

    def test_basic_string_escapes_in_quoted_components(self):
        src = '"a\\"b" = 1\n'
        doc = teptris.loads_doc(src)
        doc.set_value('"a\\"b"', "2")
        self.assertEqual(doc.emit_preserving(), '"a\\"b" = 2\n')

    def test_whitespace_around_dots_is_ignored(self):
        doc = teptris.loads_doc("[t]\nx = 1\n")
        doc.set_value(" t . x ", "2")
        self.assertEqual(doc.emit_preserving(), "[t]\nx = 2\n")

    def test_array_index_components(self):
        doc = teptris.loads_doc("[[items]]\nx = 1\n[[items]]\nx = 2\n")
        doc.set_value("items.1.x", "9")
        self.assertEqual(doc.emit_preserving(),
                         "[[items]]\nx = 1\n[[items]]\nx = 9\n")

        plain = teptris.loads_doc("arr = [10, 20]\n")
        plain.set_value("arr.0", "11")
        self.assertEqual(plain.emit_preserving(), "arr = [11, 20]\n")

    def test_path_errors(self):
        doc = teptris.loads_doc("[t]\nx = 1\narr = [1]\n")
        for path in ("missing", "t.missing"):
            with self.subTest(path=path), self.assertRaises(ValueError):
                doc.set_value(path, "1")
        with self.assertRaises(ValueError):
            doc.set_value("arr.5", "1")        # index out of range
        with self.assertRaises(ValueError):
            doc.set_value("arr.x", "1")        # array index expected
        with self.assertRaises(ValueError):
            doc.set_value("t.x.deeper", "1")   # traverses a scalar
        for bad in ("t..x", "t.", ".t", '"unterminated'):
            with self.subTest(path=bad), self.assertRaises(ValueError):
                doc.set_value(bad, "1")
        with self.assertRaises(TypeError):
            doc.set_value(1, "1")
        with self.assertRaises(TypeError):
            doc.set_value("t.x", b"1")
        # none of the failed calls touched the document
        self.assertEqual(doc.emit_preserving(), "[t]\nx = 1\narr = [1]\n")


class CstRejectionsTest(unittest.TestCase):
    def test_rejections(self):
        src = "[t]\nx = 1\narr = [1]\nitems = [{a = 1}]\n"
        doc = teptris.loads_doc(src)
        bad_calls = [
            # path walk rejects before the engine is reached
            ("array_append scalar", lambda: doc.array_append("t.x", "1")),
            ("table_remove scalar", lambda: doc.table_remove("t.x", "x")),
            ("table_set scalar", lambda: doc.table_set("t.x", "k", "1")),
            # the engine rejects non-table / non-array targets
            ("table_set array", lambda: doc.table_set("t.arr", "k", "1")),
            ("table_remove array",
             lambda: doc.table_remove("t.arr", "0")),
            ("array_append table", lambda: doc.array_append("t", "1")),
            # sections are structure: not replaceable, removable or appendable
            ("set_value root", lambda: doc.set_value("", "1")),
            ("set_value section", lambda: doc.set_value("t", "1")),
            ("table_remove section key",
             lambda: doc.table_remove("", "t")),
            # an absent key
            ("table_remove absent key",
             lambda: doc.table_remove("t", "nope")),
            # text that is not exactly one TOML value
            ("set_value two values", lambda: doc.set_value("t.x", "1 2")),
            ("set_value trailing comment",
             lambda: doc.set_value("t.x", "1 # c")),
            ("set_value unterminated",
             lambda: doc.set_value("t.x", "[1,")),
            ("set_value empty text", lambda: doc.set_value("t.x", "")),
            ("table_set bad text", lambda: doc.table_set("t", "k", "=")),
            ("table_set empty text", lambda: doc.table_set("t", "k", "")),
        ]
        for label, call in bad_calls:
            with self.subTest(case=label), self.assertRaises(ValueError):
                call()
        # every rejected mutation left the document untouched
        self.assertEqual(teptris.loads(teptris.dumps_doc(doc)),
                         {"t": {"x": 1, "arr": [1],
                                "items": [{"a": 1}]}})
        self.assertEqual(doc.emit_preserving(), src)

    def test_array_append_rejects_an_array_of_tables(self):
        src = "[[items]]\nx = 1\n"
        doc = teptris.loads_doc(src)
        with self.assertRaises(ValueError):
            doc.array_append("items", "{a = 2}")
        self.assertEqual(doc.emit_preserving(), src)

    def test_insert_into_implicit_parent_has_no_anchor(self):
        doc = teptris.loads_doc("[a.b]\nx = 1\n")
        doc.table_set("a", "c", "1")
        with self.assertRaises(ValueError):
            doc.emit_preserving()


class CstRenameKeyTest(unittest.TestCase):
    """teptris-py#200; engine teptris#260 — format-preserving key rename."""

    SRC = (
        "# header\n"
        'title = "demo"  # keep\n'
        "'q key' = 1\n"
        "[t]\n"
        "x = 2  # trailing\n"
        "[d]\n"
        "a.b = 3\n"
        '"q.k" = 4\n'
    )

    def test_rename_keeps_the_lines_other_bytes(self):
        doc = teptris.loads_doc(self.SRC)
        doc.rename_key("", "title", "name")
        self.assertEqual(
            doc.emit_preserving(),
            "# header\n"
            'name = "demo"  # keep\n'
            "'q key' = 1\n"
            "[t]\n"
            "x = 2  # trailing\n"
            "[d]\n"
            "a.b = 3\n"
            '"q.k" = 4\n')
        # the DOM moved with the bytes
        self.assertEqual(teptris.loads(teptris.dumps_doc(doc)),
                         teptris.loads(doc.emit_preserving()))

    def test_rename_quoted_dotted_and_inline_keys(self):
        # a decoded key name that needs quoting is spelled quoted
        doc = teptris.loads_doc(self.SRC)
        doc.rename_key("", "q key", "q2")
        self.assertEqual(doc.emit_preserving(),
                         "# header\n"
                         'title = "demo"  # keep\n'
                         "q2 = 1\n"
                         "[t]\n"
                         "x = 2  # trailing\n"
                         "[d]\n"
                         "a.b = 3\n"
                         '"q.k" = 4\n')

        # a dotted key line replaces only its last component
        doc2 = teptris.loads_doc(self.SRC)
        doc2.rename_key("d.a", "b", "bb")
        self.assertEqual(doc2.emit_preserving(),
                         "# header\n"
                         'title = "demo"  # keep\n'
                         "'q key' = 1\n"
                         "[t]\n"
                         "x = 2  # trailing\n"
                         "[d]\n"
                         "a.bb = 3\n"
                         '"q.k" = 4\n')

        # a quoted key with a dot in its name: the new name quotes too
        doc3 = teptris.loads_doc(self.SRC)
        doc3.rename_key("d", "q.k", "new.dot")
        self.assertEqual(doc3.emit_preserving(),
                         "# header\n"
                         'title = "demo"  # keep\n'
                         "'q key' = 1\n"
                         "[t]\n"
                         "x = 2  # trailing\n"
                         "[d]\n"
                         "a.b = 3\n"
                         "'new.dot' = 4\n")

        # an inline-table member re-emits the whole inline table
        doc4 = teptris.loads_doc("t = { a = 1, b = 2 }  # c\nz = 0\n")
        doc4.rename_key("t", "a", "aa")
        self.assertEqual(doc4.emit_preserving(),
                         "t = {aa = 1, b = 2}  # c\nz = 0\n")

    def test_rename_section_key_and_fresh_key(self):
        doc = teptris.loads_doc("[t]\nx = 1  # keep\n")
        doc.rename_key("t", "x", "y")
        self.assertEqual(doc.emit_preserving(), "[t]\ny = 1  # keep\n")

        # a fresh key inserted by table_set is emitted under the new name
        doc2 = teptris.loads_doc("[t]\nx = 1\n")
        doc2.table_set("t", "fresh", "2")
        doc2.rename_key("t", "fresh", "renamed")
        self.assertEqual(doc2.emit_preserving(),
                         "[t]\nx = 1\nrenamed = 2\n")

        # renaming to the same decoded name is a no-op (spelling kept)
        doc3 = teptris.loads_doc('"a" = 1\n')
        doc3.rename_key("", "a", "a")
        self.assertEqual(doc3.emit_preserving(), '"a" = 1\n')

    def test_rename_array_of_tables_element_key(self):
        doc = teptris.loads_doc(
            "[[items]]\nsku = 'A'\n[[items]]\nsku = 'B'\n"
        )
        doc.rename_key("items.1", "sku", "code")
        self.assertEqual(doc.emit_preserving(),
                         "[[items]]\nsku = 'A'\n"
                         "[[items]]\ncode = 'B'\n")
        self.assertEqual(teptris.loads(doc.emit_preserving()),
                         {"items": [{"sku": "A"}, {"code": "B"}]})

    def test_rename_rejections_leave_the_document_untouched(self):
        src = "[t]\nx = 1\ny = 2\n[t.sub]\nz = 3\n"
        bad_calls = [
            ("absent key", lambda d: d.rename_key("t", "nope", "x")),
            ("collision", lambda d: d.rename_key("t", "x", "y")),
            ("empty new_key", lambda d: d.rename_key("t", "x", "")),
            ("control byte in new_key",
             lambda d: d.rename_key("t", "x", "a\nb")),
            ("section is not a key",
             lambda d: d.rename_key("", "t", "u")),
            ("non-table target",
             lambda d: d.rename_key("t.x", "x", "q")),
            ("malformed path", lambda d: d.rename_key("t..x", "x", "q")),
            ("absent table", lambda d: d.rename_key("missing", "x", "q")),
        ]
        for label, call in bad_calls:
            doc = teptris.loads_doc(src)
            with self.subTest(case=label), self.assertRaises(ValueError):
                call(doc)
            self.assertEqual(doc.emit_preserving(), src, label)
        doc = teptris.loads_doc(src)
        for call in (
            lambda: doc.rename_key(1, "x", "y"),
            lambda: doc.rename_key("t", 1, "y"),
            lambda: doc.rename_key("t", "x", b"y"),
        ):
            with self.subTest(call=call), self.assertRaises(TypeError):
                call()
        self.assertEqual(doc.emit_preserving(), src)


class CstRemoveTableTest(unittest.TestCase):
    """teptris-py#200; engine teptris#260 — section removal."""

    SRC = (
        "# top\n"
        "a = 1\n"
        "\n"
        "# about t\n"
        "[t]  # header\n"
        "x = 1  # trailing\n"
        "\n"
        "[t.sub]\n"
        "y = 2\n"
        "\n"
        "[[items]]\n"
        "sku = 'A'\n"
        "\n"
        "[[items]]\n"
        "sku = 'B'\n"
        "\n"
        "# tail\n"
    )

    def test_remove_table_drops_its_whole_subtree(self):
        doc = teptris.loads_doc(self.SRC)
        doc.remove_table("t")
        self.assertEqual(doc.emit_preserving(),
                         "# top\n"
                         "a = 1\n"
                         "\n"
                         "# about t\n"
                         "\n"
                         "\n"
                         "[[items]]\n"
                         "sku = 'A'\n"
                         "\n"
                         "[[items]]\n"
                         "sku = 'B'\n"
                         "\n"
                         "# tail\n")
        # the DOM matches the preserved output
        self.assertEqual(teptris.loads(teptris.dumps_doc(doc)),
                         teptris.loads(doc.emit_preserving()))
        self.assertEqual(teptris.loads(doc.emit_preserving()),
                         {"a": 1,
                          "items": [{"sku": "A"}, {"sku": "B"}]})

    def test_remove_single_array_of_tables_element(self):
        doc = teptris.loads_doc(self.SRC)
        doc.remove_table("items.0")
        self.assertEqual(doc.emit_preserving(),
                         "# top\n"
                         "a = 1\n"
                         "\n"
                         "# about t\n"
                         "[t]  # header\n"
                         "x = 1  # trailing\n"
                         "\n"
                         "[t.sub]\n"
                         "y = 2\n"
                         "\n"
                         "\n"
                         "[[items]]\n"
                         "sku = 'B'\n"
                         "\n"
                         "# tail\n")

    def test_remove_whole_array_of_tables_section(self):
        doc = teptris.loads_doc(self.SRC)
        doc.remove_table("items")
        self.assertEqual(doc.emit_preserving(),
                         "# top\n"
                         "a = 1\n"
                         "\n"
                         "# about t\n"
                         "[t]  # header\n"
                         "x = 1  # trailing\n"
                         "\n"
                         "[t.sub]\n"
                         "y = 2\n"
                         "\n"
                         "\n"
                         "\n"
                         "# tail\n")
        self.assertEqual(teptris.loads(teptris.dumps_doc(doc)),
                         teptris.loads(doc.emit_preserving()))
        self.assertNotIn("items", teptris.loads(doc.emit_preserving()))

    def test_remove_quoted_table_and_crlf(self):
        doc = teptris.loads_doc('["t.1"]\r\nx = 1\r\n[z]\r\ny = 2\r\n')
        doc.remove_table('"t.1"')
        self.assertEqual(doc.emit_preserving(), "[z]\r\ny = 2\r\n")

    def test_remove_rejections_leave_the_document_untouched(self):
        src = "[t]\nx = 1\n[t.sub]\ny = 2\n"
        bad_calls = [
            ("root", lambda d: d.remove_table("")),
            ("absent", lambda d: d.remove_table("nope")),
            ("scalar", lambda d: d.remove_table("t.x")),
            ("malformed path", lambda d: d.remove_table("t..x")),
        ]
        for label, call in bad_calls:
            doc = teptris.loads_doc(src)
            with self.subTest(case=label), self.assertRaises(ValueError):
                call(doc)
            self.assertEqual(doc.emit_preserving(), src, label)
        # an implicit parent has no header of its own
        doc = teptris.loads_doc("[a.b]\nc = 1\n")
        with self.assertRaises(ValueError):
            doc.remove_table("a")
        # an inline table is a value, not a section
        doc2 = teptris.loads_doc("t = {x = 1}\n")
        with self.assertRaises(ValueError):
            doc2.remove_table("t")
        # a dotted-key intermediate is not an explicit section
        doc3 = teptris.loads_doc("[d]\na.b = 1\n")
        with self.assertRaises(ValueError):
            doc3.remove_table("d.a")
        # removal is not idempotent
        doc4 = teptris.loads_doc(src)
        doc4.remove_table("t")
        with self.assertRaises(ValueError):
            doc4.remove_table("t")
        # non-string path
        doc5 = teptris.loads_doc(src)
        with self.assertRaises(TypeError):
            doc5.remove_table(1)
        self.assertEqual(doc5.emit_preserving(), src)


if __name__ == "__main__":
    unittest.main()
