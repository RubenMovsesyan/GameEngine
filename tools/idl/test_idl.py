"""Tests for tools/idl: the parser's model and errors, and the generator's write-if-changed.
The generated C++ itself is tested by templates/sandboxes/config_test.

    python3 -m unittest discover -s tools/idl
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_cpp  # noqa: E402
import parse  # noqa: E402


class Files:
    """Schemas written to a temporary directory."""

    def __init__(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def write(self, name: str, text: str) -> Path:
        path = self.dir / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path


class ParseTest(unittest.TestCase):
    def setUp(self) -> None:
        self.files = Files()
        self.addCleanup(self.files.tmp.cleanup)

    def parse(self, text: str, name: str = "t.idl", include_dirs=None) -> parse.Spec:
        return parse.parse_file(self.files.write(name, text), include_dirs)

    def error(self, text: str, line: int, message: str) -> None:
        with self.assertRaises(parse.IdlError) as caught:
            self.parse(text)
        text = str(caught.exception)
        self.assertIn(f"t.idl:{line}: ", text)
        self.assertIn(message, text)

    def test_model(self) -> None:
        spec = self.parse("""
            module engine {
              /// Where assets come from.
              enum AssetMode {
                /// Files as authored.
                source, cooked };
              /// assets:
              struct Assets {
                /// The root.
                @default("assets") string source;
                @default(cooked) AssetMode mode;
                @default(TRUE) boolean hot_reload;
                @default(512) @range(min=0, max=65536) @unit("MiB") unsigned long budget;
                @default(-1.5e2) double scale;
                @optional string note;
                sequence<sequence<long>, 4> grid;
                long a, b;
              };
            };
        """)
        enum, struct = spec.definitions
        self.assertEqual(enum.qualified, "engine::AssetMode")
        self.assertEqual(enum.doc, "Where assets come from.")
        self.assertEqual([(v.name, v.doc) for v in enum.values], [("source", "Files as authored."), ("cooked", "")])
        self.assertEqual(struct.qualified, "engine::Assets")
        fields = {f.name: f for f in struct.fields}
        self.assertEqual(list(fields), ["source", "mode", "hot_reload", "budget", "scale", "note", "grid", "a", "b"])
        self.assertEqual((fields["source"].default, fields["source"].doc), ("assets", "The root."))
        self.assertEqual((fields["mode"].type.kind, fields["mode"].type.ref, fields["mode"].default), ("enum", enum, "cooked"))
        self.assertIs(fields["hot_reload"].default, True)
        budget = fields["budget"]
        self.assertEqual((budget.type.bits, budget.type.signed, budget.default, budget.min, budget.max, budget.unit),
                         (32, False, 512, 0.0, 65536.0, "MiB"))
        self.assertEqual(fields["scale"].default, -150.0)
        self.assertTrue(fields["note"].optional)
        self.assertEqual(fields["grid"].type.name, "sequence<sequence<long>>")
        self.assertEqual(fields["grid"].type.element.element.bits, 32)

    def test_integer_spellings(self) -> None:
        spec = self.parse("struct S { unsigned short a; long long b; unsigned long long c; uint8 d; int64 e; octet f; short g; };")
        self.assertEqual([(f.type.bits, f.type.signed) for f in spec.structs()[0].fields],
                         [(16, False), (64, True), (64, False), (8, False), (64, True), (8, False), (16, True)])

    def test_scoping_and_includes(self) -> None:
        self.files.write("lib/common.idl", "module common { enum Mode { a, b }; struct Size { long w; }; };")
        self.files.write("base.idl", '#include <common.idl>\nmodule base { struct Pair { common::Size x; }; };')
        spec = self.parse("""
            #include "base.idl"
            module game {
              struct Inner { long v; };
              module deep {
                struct Uses {
                  Inner inner;              // found in an enclosing module
                  common::Size size;        // from an include of an include
                  ::base::Pair pair;
                  @default(b) common::Mode mode;
                };
              };
            };
        """, include_dirs=[self.files.dir / "lib"])
        self.assertEqual([s.path.name for s in spec.includes], ["base.idl"])
        uses = spec.structs()[-1]
        self.assertEqual(uses.scope, ("game", "deep"))
        self.assertEqual([f.type.ref.qualified for f in uses.fields],
                         ["game::Inner", "common::Size", "base::Pair", "common::Mode"])
        self.assertEqual([d.qualified for d in spec.definitions], ["game::Inner", "game::deep::Uses"])

    def test_errors(self) -> None:
        cases = [
            ("union U { };", 1, "`union` is not in the config IDL subset"),
            ("struct S {\n  any x; };", 2, "`any` is not in the config IDL subset"),
            ("struct S { long x[3]; };", 1, "arrays are not in the config IDL subset"),
            ("struct S : T { };", 1, "inheritance"),
            ("struct S;", 1, "forward declarations"),
            ("struct S {\n  Missing m; };", 2, "unknown type `Missing` (declare it before use)"),
            ("struct S { S s; };", 1, "S can't contain itself"),
            ("module m { struct S { sequence<m::S> s; }; };", 1, "S can't contain itself"),
            ("struct S { long a; long a; };", 1, "`a` is already a member"),
            ("struct S { long a; };\nstruct S { long b; };", 2, "`S` is already defined"),
            ("enum E { a, a };", 1, "`a` is already in E"),
            ("struct S {\n  @key long a; };", 2, "unsupported annotation @key"),
            ("struct S { @default(TRUE) long a; };", 1, "expected a whole number, found `TRUE`"),
            ("struct S { @default(1) boolean a; };", 1, "expected TRUE or FALSE"),
            ("struct S { @default(300) octet a; };", 1, "300 doesn't fit in octet"),
            ("struct S { @default(-1) unsigned long a; };", 1, "doesn't fit"),
            ("struct S { @default(1.5) long a; };", 1, "expected a whole number"),
            ("struct S { @default(x) string a; };", 1, "expected a quoted string"),
            ("enum E { a, b };\nstruct S { @default(c) E e; };", 2, "`c` is not one of a, b"),
            ("struct T { long v; };\nstruct S { @default(1) T t; };", 2, "can't have a @default"),
            ("struct S { @range(min=5, max=1) long a; };", 1, "min 5 is above max 1"),
            ("struct S { @default(0) @range(min=1) long a; };", 1, "outside its range"),
            ("struct S { @range(min=1) string a; };", 1, "which isn't a number"),
            ("struct S { @optional @default(1) long a; };", 1, "@optional: it has no @default"),
            ("struct S { @unit(ms) long a; };", 1, "@unit takes a string"),
            ("struct S { long class; };", 1, "`class` is a C++ keyword"),
            ("struct S { long double d; };", 1, "`long double`"),
            ("struct S { long a }", 1, "expected `;`"),
            ("#include \"nope.idl\"", 1, "can't find `nope.idl`"),
            ("struct S { long a; }; $", 1, "unexpected character '$'"),
            ("module m { #include \"x.idl\"\n };", 1, "#include inside a module"),
        ]
        for text, line, message in cases:
            with self.subTest(text=text):
                self.error(text, line, message)

    def test_include_cycle(self) -> None:
        self.files.write("a.idl", '#include "b.idl"\n')
        self.files.write("b.idl", '#include "a.idl"\n')
        with self.assertRaises(parse.IdlError) as caught:
            parse.parse_file(self.files.dir / "a.idl")
        self.assertIn("#include cycle", str(caught.exception))

    def test_comments_and_docs(self) -> None:
        spec = self.parse("""
            /* a block
               comment */
            // a plain comment: not a doc
            /// first line
            /// second line
            struct S {
              long a; // trailing, ignored
              /// doc of b
              long b;
            };
        """)
        struct = spec.structs()[0]
        self.assertEqual(struct.doc, "first line second line")
        self.assertEqual([f.doc for f in struct.fields], ["", "doc of b"])


class GenerateTest(unittest.TestCase):
    def test_rewrites_only_on_change(self) -> None:
        files = Files()
        self.addCleanup(files.tmp.cleanup)
        idl = files.write("s.idl", "module m { struct S { @default(1) long a; }; };")
        out = files.dir / "out"
        self.assertEqual(sorted(p.name for p in gen_cpp.generate(idl, out, [])), ["s.cpp", "s.hpp"])
        self.assertEqual(gen_cpp.generate(idl, out, []), [])  # unchanged: nothing rewritten
        header = (out / "s.hpp").read_text()
        self.assertIn("namespace m {", header)
        self.assertIn("std::int32_t a = 1;", header)
        idl.write_text("module m { struct S { @default(2) long a; }; };")
        self.assertEqual(sorted(p.name for p in gen_cpp.generate(idl, out, [])), ["s.cpp", "s.hpp"])
        idl.write_text("module m {\n  // only a comment changed\n  struct S { @default(2) long a; };\n};")
        self.assertEqual(gen_cpp.generate(idl, out, []), [])

    def test_defaults_in_cpp(self) -> None:
        files = Files()
        self.addCleanup(files.tmp.cleanup)
        idl = files.write("d.idl", """
            enum E { x, y };
            struct S {
              @default(-9223372036854775808) long long lo;
              @default(4294967295) unsigned long u;
              @default(0.1) float f;
              @default("a \\"q\\" \\\\ b") string s;
              @default(y) E e;
              @default(FALSE) boolean b;
            };
        """)
        header = gen_cpp.header(parse.parse_file(idl), "d", "d.idl")
        for expected in ["std::int64_t lo = INT64_MIN;", "std::uint32_t u = 4294967295;", "float f = 0.1f;",
                         r'std::string s = "a \"q\" \\ b";', "::E e = ::E::y;", "bool b = false;"]:
            self.assertIn(expected, header)

    def test_sections_register(self) -> None:
        files = Files()
        self.addCleanup(files.tmp.cleanup)
        idl = files.write("g.idl", "module g { struct Game { long a; }; struct Sections { Game game; }; };")
        source = gen_cpp.source(parse.parse_file(idl), "g", "g.idl")
        self.assertIn("#include <engine/config/sections.hpp>", source)
        self.assertIn('config::registerSection({"game", &config::structInfo<::g::Game>()', source)
        plain = gen_cpp.source(parse.parse_file(files.write("p.idl", "struct S { long a; };")), "p", "p.idl")
        self.assertNotIn("registerSection", plain)  # no Sections struct: nothing registered

    def test_sections_fields_are_structs(self) -> None:
        files = Files()
        self.addCleanup(files.tmp.cleanup)
        for body in ["long game;", "@optional Game game;", "sequence<Game> game;"]:
            idl = files.write("bad.idl", f"struct Game {{ long a; }}; struct Sections {{ {body} }};")
            with self.assertRaises(parse.IdlError) as raised:
                gen_cpp.source(parse.parse_file(idl), "bad", "bad.idl")
            self.assertIn("a section is a struct", str(raised.exception))



if __name__ == "__main__":
    unittest.main()
