"""Parses the OMG IDL 4 subset that config schemas use into a plain Python model.

Stdlib only, so any Python tool can read a schema:

    import sys; sys.path.insert(0, "external/GameEngine/tools/idl")
    import parse
    spec = parse.parse_file("schema/game.idl")
    for struct in spec.structs(): ...

The subset (docs: src/engine/docs/config/schema.html):
  - module, struct, enum; #include "file.idl" (or <file.idl>, searched in include_dirs)
  - boolean, string, octet, short, long, long long (and unsigned), int8..uint64, float, double,
    sequence<T>, and structs / enums declared earlier (declare before use, as IDL requires)
  - annotations: @default(v) @range(min=a, max=b) @min(a) @max(b) @unit("s") @optional
  - /// doc comments, kept as the description of the next definition, member or enumerator
Anything else (unions, interfaces, typedefs, arrays, ...) is an error naming the line.
"""

from __future__ import annotations

import ast
import re
from dataclasses import dataclass, field
from pathlib import Path


class IdlError(Exception):
    """A problem in a schema: the message starts with file:line."""


# ---- model ------------------------------------------------------------------------------------

# Integer types: IDL spelling -> (bits, signed).
INTEGERS = {
    "octet": (8, False), "uint8": (8, False), "int8": (8, True),
    "short": (16, True), "int16": (16, True), "unsigned short": (16, False), "uint16": (16, False),
    "long": (32, True), "int32": (32, True), "unsigned long": (32, False), "uint32": (32, False),
    "long long": (64, True), "int64": (64, True), "unsigned long long": (64, False), "uint64": (64, False),
}
FLOATS = {"float": 32, "double": 64}


@dataclass
class Type:
    kind: str  # "bool" | "int" | "float" | "string" | "sequence" | "struct" | "enum"
    name: str  # as written: "unsigned long", "sequence<Pack>", "engine::AssetMode"
    bits: int = 0  # int / float
    signed: bool = False  # int
    element: "Type | None" = None  # sequence
    ref: "Struct | Enum | None" = None  # struct / enum


@dataclass
class Field:
    name: str
    type: Type
    line: int
    doc: str = ""
    default: object = None  # bool, int, float, str, or an enumerator name; None = no @default
    default_text: str = ""  # @default as written
    min: float | None = None
    max: float | None = None
    unit: str = ""
    optional: bool = False


@dataclass
class EnumValue:
    name: str
    doc: str = ""


@dataclass
class Enum:
    name: str
    scope: tuple[str, ...]  # enclosing modules
    file: Path
    line: int
    doc: str = ""
    values: list[EnumValue] = field(default_factory=list)

    @property
    def qualified(self) -> str:
        return "::".join(self.scope + (self.name,))


@dataclass
class Struct:
    name: str
    scope: tuple[str, ...]
    file: Path
    line: int
    doc: str = ""
    fields: list[Field] = field(default_factory=list)

    @property
    def qualified(self) -> str:
        return "::".join(self.scope + (self.name,))


@dataclass
class Spec:
    path: Path
    includes: list["Spec"] = field(default_factory=list)  # in #include order
    definitions: list["Struct | Enum"] = field(default_factory=list)  # this file's, in order

    def structs(self) -> list[Struct]:
        return [d for d in self.definitions if isinstance(d, Struct)]

    def enums(self) -> list[Enum]:
        return [d for d in self.definitions if isinstance(d, Enum)]


# ---- lexer ------------------------------------------------------------------------------------

UNSUPPORTED = {
    "union", "interface", "any", "typedef", "const", "valuetype", "exception", "bitmask", "bitset",
    "map", "wstring", "wchar", "char", "fixed", "native", "abstract", "local", "component", "home",
    "porttype", "connector", "eventtype", "attribute", "readonly", "oneway", "switch", "case",
}
CPP_KEYWORDS = {
    "alignas", "alignof", "and", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch",
    "char", "class", "compl", "concept", "const", "consteval", "constexpr", "constinit", "continue",
    "decltype", "default", "delete", "do", "double", "else", "enum", "explicit", "export", "extern",
    "false", "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace",
    "new", "noexcept", "not", "nullptr", "operator", "or", "private", "protected", "public",
    "register", "requires", "return", "short", "signed", "sizeof", "static", "struct", "switch",
    "template", "this", "throw", "true", "try", "typedef", "typeid", "typename", "union", "unsigned",
    "using", "virtual", "void", "volatile", "while", "xor",
}

TOKEN = re.compile(
    r"""
    (?P<doc>///[^\n]*)
  | (?P<comment>//[^\n]*|/\*.*?\*/)
  | (?P<directive>\#[^\n]*)
  | (?P<string>"(?:[^"\\\n]|\\.)*")
  | (?P<number>-?(?:0[xX][0-9a-fA-F]+|(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?))
  | (?P<ident>[A-Za-z_][A-Za-z0-9_]*)
  | (?P<punct>::|[{}();:<>,=@\[\]])
  | (?P<space>\s+)
  | (?P<bad>.)
    """,
    re.VERBOSE | re.DOTALL,
)


@dataclass
class Token:
    kind: str
    text: str
    line: int


def tokenize(text: str, path: Path) -> list[Token]:
    tokens = []
    line = 1
    for match in TOKEN.finditer(text):
        kind, value = match.lastgroup, match.group()
        if kind == "bad":
            raise IdlError(f"{path}:{line}: unexpected character {value!r}")
        if kind == "doc":
            tokens.append(Token("doc", value[3:].strip(), line))
        elif kind not in ("comment", "space"):
            tokens.append(Token(kind, value, line))
        line += value.count("\n")
    tokens.append(Token("end", "", line))
    return tokens


# ---- parser -----------------------------------------------------------------------------------


class Parser:
    def __init__(self, path: Path, include_dirs: list[Path], cache: dict[Path, Spec], stack: list[Path]):
        self.path = path
        self.include_dirs = include_dirs
        self.cache = cache
        self.stack = stack
        self.tokens = tokenize(path.read_text(), path)
        self.pos = 0
        self.doc: list[str] = []
        self.spec = Spec(path)
        # Every definition visible here: this file's so far, and its includes'. Qualified name -> decl.
        self.visible: dict[str, Struct | Enum] = {}

    # -- tokens --
    def error(self, message: str, line: int | None = None) -> IdlError:
        return IdlError(f"{self.path}:{line if line is not None else self.peek().line}: {message}")

    def peek(self) -> Token:
        while self.tokens[self.pos].kind == "doc":
            self.doc.append(self.tokens[self.pos].text)
            self.pos += 1
        return self.tokens[self.pos]

    def next(self) -> Token:
        token = self.peek()
        self.pos += 1
        return token

    def take_doc(self) -> str:
        self.peek()
        doc, self.doc = " ".join(self.doc).strip(), []
        return doc

    def accept(self, text: str) -> bool:
        if self.peek().text == text and self.peek().kind in ("punct", "ident"):
            self.pos += 1
            return True
        return False

    def expect(self, text: str) -> Token:
        token = self.next()
        if token.text != text:
            raise self.error(f"expected `{text}`, found `{token.text or 'end of file'}`", token.line)
        return token

    def ident(self, what: str) -> Token:
        token = self.next()
        if token.kind != "ident":
            raise self.error(f"expected {what}, found `{token.text or 'end of file'}`", token.line)
        if token.text in UNSUPPORTED:
            raise self.error(f"`{token.text}` is not in the config IDL subset", token.line)
        return token

    def scoped_name(self) -> tuple[str, int]:
        line = self.peek().line
        parts = []
        if self.accept("::"):
            parts.append("")
        parts.append(self.ident("a name").text)
        while self.accept("::"):
            parts.append(self.ident("a name").text)
        return "::".join(parts), line

    # -- spec --
    def parse(self) -> Spec:
        self.definitions(scope=())
        if self.peek().kind != "end":
            raise self.error(f"unexpected `{self.peek().text}`")
        return self.spec

    def definitions(self, scope: tuple[str, ...]) -> None:
        while True:
            token = self.peek()
            if token.kind == "end" or token.text == "}":
                return
            if token.kind == "directive":
                self.directive(self.next(), scope)
                continue
            annotations = self.annotations()
            token = self.peek()
            if token.text == "module":
                if annotations:
                    raise self.error("a module takes no annotations", token.line)
                self.next()
                self.take_doc()
                name = self.ident("a module name")
                self.check_name(name)
                self.expect("{")
                self.definitions(scope + (name.text,))
                self.expect("}")
                self.expect(";")
            elif token.text == "struct":
                self.struct(scope, annotations)
            elif token.text == "enum":
                self.enum(scope, annotations)
            elif token.kind == "ident" and token.text in UNSUPPORTED:
                raise self.error(f"`{token.text}` is not in the config IDL subset (module, struct, enum)")
            else:
                raise self.error(f"expected module, struct or enum, found `{token.text}`")

    def directive(self, token: Token, scope: tuple[str, ...]) -> None:
        match = re.fullmatch(r'#\s*include\s*(?:"([^"]+)"|<([^>]+)>)\s*', token.text)
        if not match:
            if re.match(r"#\s*(pragma|ifndef|define|endif|ifdef)\b", token.text):
                return  # include guards and pragmas: nothing to do
            raise self.error(f"unsupported directive `{token.text}`", token.line)
        if scope:
            raise self.error("#include inside a module", token.line)
        quoted, angled = match.groups()
        name = quoted or angled
        candidates = ([self.path.parent / name] if quoted else []) + [d / name for d in self.include_dirs]
        found = next((c.resolve() for c in candidates if c.is_file()), None)
        if found is None:
            raise self.error(f"can't find `{name}` (searched: {', '.join(str(c.parent) for c in candidates)})", token.line)
        included = parse_file(found, self.include_dirs, self.cache, self.stack)
        if included not in self.spec.includes:
            self.spec.includes.append(included)
        for spec in [included, *all_includes(included)]:
            for decl in spec.definitions:
                self.visible[decl.qualified] = decl

    def annotations(self) -> list[tuple[str, int, object]]:
        found = []
        while self.peek().text == "@":
            line = self.next().line
            name, _ = self.scoped_name()
            args: object = None
            if self.accept("("):
                args = self.annotation_args()
                self.expect(")")
            found.append((name, line, args))
        return found

    def annotation_args(self) -> object:
        # Either one value, or name=value pairs (a dict).
        if self.peek().kind == "ident" and self.tokens[self.pos + 1].text == "=":
            pairs = {}
            while True:
                key = self.ident("a parameter name").text
                self.expect("=")
                pairs[key] = self.const_value()
                if not self.accept(","):
                    return pairs
        return self.const_value()

    def const_value(self) -> tuple[str, str]:
        """(kind, text): kind is number, string, bool or name."""
        token = self.peek()
        if token.kind == "number":
            self.next()
            return ("number", token.text)
        if token.kind == "string":
            self.next()
            return ("string", token.text)
        if token.text in ("TRUE", "FALSE"):
            self.next()
            return ("bool", token.text)
        if token.kind == "ident" or token.text == "::":
            name, _ = self.scoped_name()
            return ("name", name)
        raise self.error(f"expected a value, found `{token.text}`")

    def check_name(self, token: Token) -> None:
        if token.text in CPP_KEYWORDS:
            raise self.error(f"`{token.text}` is a C++ keyword; pick another name", token.line)

    def declare(self, decl: Struct | Enum) -> None:
        if decl.qualified in self.visible:
            raise self.error(f"`{decl.qualified}` is already defined", decl.line)
        self.visible[decl.qualified] = decl
        self.spec.definitions.append(decl)

    def struct(self, scope: tuple[str, ...], annotations: list) -> None:
        if annotations:
            raise self.error("a struct takes no annotations", annotations[0][1])
        self.expect("struct")
        doc = self.take_doc()
        name = self.ident("a struct name")
        self.check_name(name)
        if self.peek().text == ":":
            raise self.error("struct inheritance is not in the config IDL subset")
        if self.peek().text == ";":
            raise self.error("forward declarations are not in the config IDL subset")
        struct = Struct(name.text, scope, self.path, name.line, doc)
        self.expect("{")
        names = set()
        while not self.accept("}"):
            member_annotations = self.annotations()
            member_type = self.type(scope, struct)
            while True:
                member_doc = self.take_doc()
                member = self.ident("a member name")
                self.check_name(member)
                if self.peek().text == "[":
                    raise self.error("arrays are not in the config IDL subset; use sequence<T>")
                if member.text in names:
                    raise self.error(f"`{member.text}` is already a member of {name.text}", member.line)
                names.add(member.text)
                f = Field(member.text, member_type, member.line, member_doc)
                self.apply_annotations(f, member_annotations)
                struct.fields.append(f)
                if not self.accept(","):
                    break
            self.expect(";")
        self.expect(";")
        self.declare(struct)

    def enum(self, scope: tuple[str, ...], annotations: list) -> None:
        if annotations:
            raise self.error("an enum takes no annotations", annotations[0][1])
        self.expect("enum")
        doc = self.take_doc()
        name = self.ident("an enum name")
        self.check_name(name)
        enum = Enum(name.text, scope, self.path, name.line, doc)
        self.expect("{")
        while True:
            if self.peek().text == "@":
                raise self.error("enumerator annotations are not in the config IDL subset")
            value_doc = self.take_doc()
            value = self.ident("an enumerator")
            self.check_name(value)
            if any(v.name == value.text for v in enum.values):
                raise self.error(f"`{value.text}` is already in {name.text}", value.line)
            enum.values.append(EnumValue(value.text, value_doc))
            if not self.accept(","):
                break
        self.expect("}")
        self.expect(";")
        self.declare(enum)

    def type(self, scope: tuple[str, ...], within: Struct) -> Type:
        token = self.peek()
        if token.text == "sequence":
            self.next()
            self.expect("<")
            element = self.type(scope, within)
            if self.accept(","):
                if self.next().kind != "number":
                    raise self.error("expected a sequence bound")
            self.expect(">")
            return Type("sequence", f"sequence<{element.name}>", element=element)
        if token.text == "string":
            self.next()
            if self.accept("<"):
                if self.next().kind != "number":
                    raise self.error("expected a string bound")
                self.expect(">")
            return Type("string", "string")
        if token.text == "boolean":
            self.next()
            return Type("bool", "boolean")
        if token.text in FLOATS:
            self.next()
            return Type("float", token.text, bits=FLOATS[token.text])
        if token.text == "long" and self.tokens[self.pos + 1].text == "double":
            raise self.error("`long double` is not in the config IDL subset")
        if token.text in ("unsigned", "short", "long") or token.text in INTEGERS:
            words = [self.next().text]
            while self.peek().text in ("short", "long") and " ".join(words) in ("unsigned", "long", "unsigned long"):
                words.append(self.next().text)
            spelled = " ".join(words)
            if spelled not in INTEGERS:
                raise self.error(f"`{spelled}` is not an integer type")
            bits, signed = INTEGERS[spelled]
            return Type("int", spelled, bits=bits, signed=signed)
        name, line = self.scoped_name()
        decl = self.resolve(name, scope, line, within)
        if isinstance(decl, Struct):
            return Type("struct", name, ref=decl)
        return Type("enum", name, ref=decl)

    def resolve(self, name: str, scope: tuple[str, ...], line: int, within: Struct) -> Struct | Enum:
        if name.startswith("::"):
            candidates = [name[2:]]
        else:
            # Innermost scope first, as IDL looks names up.
            candidates = ["::".join(scope[:i] + (name,)) for i in range(len(scope), -1, -1)]
        for candidate in candidates:
            if candidate == within.qualified:
                raise self.error(f"{within.name} can't contain itself", line)
            if candidate in self.visible:
                return self.visible[candidate]
        raise self.error(f"unknown type `{name}` (declare it before use)", line)

    def apply_annotations(self, f: Field, annotations: list) -> None:
        for name, line, args in annotations:
            if name == "default":
                if not isinstance(args, tuple):
                    raise self.error("@default takes one value", line)
                f.default, f.default_text = self.default_value(f, args, line)
            elif name == "range":
                if not isinstance(args, dict) or not set(args) <= {"min", "max"} or not args:
                    raise self.error("@range takes min= and/or max=", line)
                if "min" in args:
                    f.min = self.number(args["min"], line)
                if "max" in args:
                    f.max = self.number(args["max"], line)
            elif name in ("min", "max"):
                if not isinstance(args, tuple):
                    raise self.error(f"@{name} takes one number", line)
                setattr(f, name, self.number(args, line))
            elif name == "unit":
                if not isinstance(args, tuple) or args[0] != "string":
                    raise self.error('@unit takes a string: @unit("ms")', line)
                f.unit = unquote(args[1])
            elif name == "optional":
                if args not in (None, ("bool", "TRUE")):
                    if args == ("bool", "FALSE"):
                        continue
                    raise self.error("@optional takes no value (or TRUE / FALSE)", line)
                f.optional = True
            else:
                raise self.error(f"unsupported annotation @{name} (default, range, min, max, unit, optional)", line)
        if (f.min is not None or f.max is not None):
            target = f.type.element if f.type.kind == "sequence" else f.type
            if target.kind not in ("int", "float"):
                raise self.error(f"@range / @min / @max on `{f.name}`, which isn't a number", f.line)
            if f.min is not None and f.max is not None and f.min > f.max:
                raise self.error(f"`{f.name}`: min {f.min:g} is above max {f.max:g}", f.line)
        if f.default is not None:
            if f.optional:
                raise self.error(f"`{f.name}` is @optional: it has no @default", f.line)
            if isinstance(f.default, (int, float)) and not isinstance(f.default, bool):
                if f.min is not None and f.default < f.min or f.max is not None and f.default > f.max:
                    raise self.error(f"`{f.name}`: @default({f.default_text}) is outside its range", f.line)

    def number(self, value: tuple[str, str], line: int) -> float:
        if value[0] != "number":
            raise self.error(f"expected a number, found `{value[1]}`", line)
        return float(int(value[1], 0)) if re.fullmatch(r"-?(0[xX][0-9a-fA-F]+|\d+)", value[1]) else float(value[1])

    def default_value(self, f: Field, value: tuple[str, str], line: int) -> tuple[object, str]:
        kind, text = value
        t = f.type
        where = f"@default on `{f.name}` ({t.name})"
        if t.kind == "bool":
            if kind != "bool":
                raise self.error(f"{where}: expected TRUE or FALSE, found `{text}`", line)
            return text == "TRUE", text
        if t.kind == "int":
            if kind != "number" or not re.fullmatch(r"-?(0[xX][0-9a-fA-F]+|\d+)", text):
                raise self.error(f"{where}: expected a whole number, found `{text}`", line)
            number = int(text, 0)
            low = -(1 << (t.bits - 1)) if t.signed else 0
            high = (1 << (t.bits - 1)) - 1 if t.signed else (1 << t.bits) - 1
            if not low <= number <= high:
                raise self.error(f"{where}: {text} doesn't fit in {t.name}", line)
            return number, text
        if t.kind == "float":
            if kind != "number":
                raise self.error(f"{where}: expected a number, found `{text}`", line)
            return float(text), text
        if t.kind == "string":
            if kind != "string":
                raise self.error(f"{where}: expected a quoted string, found `{text}`", line)
            return unquote(text), text
        if t.kind == "enum":
            if kind != "name":
                raise self.error(f"{where}: expected one of {', '.join(v.name for v in t.ref.values)}", line)
            short = text.split("::")[-1]
            if short not in [v.name for v in t.ref.values]:
                raise self.error(f"{where}: `{text}` is not one of {', '.join(v.name for v in t.ref.values)}", line)
            return short, short
        raise self.error(f"{where}: a {t.kind} can't have a @default", line)


def unquote(text: str) -> str:
    return ast.literal_eval(text)  # IDL's string escapes are C's, which Python's are a superset of


def all_includes(spec: Spec) -> list[Spec]:
    """Every spec spec includes, directly or not, each once."""
    seen: list[Spec] = []
    stack = list(spec.includes)
    while stack:
        s = stack.pop()
        if s not in seen:
            seen.append(s)
            stack.extend(s.includes)
    return seen


def parse_file(path: Path | str, include_dirs: list[Path] | None = None,
               cache: dict[Path, Spec] | None = None, stack: list[Path] | None = None) -> Spec:
    """Parses path and everything it includes. Raises IdlError on the first problem."""
    path = Path(path).resolve()
    cache = {} if cache is None else cache
    stack = [] if stack is None else stack
    if path in stack:
        raise IdlError(f"{stack[-1]}: #include cycle: {' -> '.join(str(p) for p in stack + [path])}")
    if path in cache:
        return cache[path]
    if not path.is_file():
        raise IdlError(f"{path}: no such file")
    stack.append(path)
    try:
        spec = Parser(path, [Path(d).resolve() for d in include_dirs or []], cache, stack).parse()
    finally:
        stack.pop()
    cache[path] = spec
    return spec
