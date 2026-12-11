#!/usr/bin/env python3
"""Checks the node dependency rule (AGENTS.md, "The dependency rule").

A node is a directory under src/ with a build_recipe.hpp (src/engine, src/apps/cooker, ...), or a
project under templates/ with a recipe.hpp (templates/sandboxes: it uses the engine the way a
game does, and includes its own files as <sandboxes/...>), or failing that a build.cpp (a game,
templates/game: its lists sit in its build script, as they would in a game's own repo). Its
recipe declares, as literal lists:

    static constexpr std::array<std::string_view, N> nodes = {"engine"};       // nodes it uses
    static constexpr std::array<std::string_view, N> externals = {"stb", ...}; // dirs under external/

Every #include in every node must resolve to the node itself, a declared node, a declared
external include directory, or nothing in the repository (a system or generated header). Also:
the engine declares no nodes, an app never declares another app, a lib never declares an app,
nothing declares a template, every file under src/ and templates/ belongs to a node, and a
recipe's "src/..." and "templates/..." paths stay inside its node.

    tools/check_deps.py              check the repository; prints file:line: problem, exits 1 on any
    tools/check_deps.py --self-test  check a generated tree with planted violations; exits 1 unless
                                     exactly those are found
"""

import os
import re
import sys
import tempfile
from pathlib import Path

SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hpp", ".mm", ".m", ".cu", ".cuh", ".inl"}
INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*([<"])([^>"]+)[>"]')
ARRAY = r"static\s+constexpr\s+std::array<\s*std::string_view\s*,\s*(\d+)\s*>\s+{name}\s*=\s*\{{(.*?)\}};"
LITERAL = re.compile(r'"([^"]*)"')


class Node:
    def __init__(self, root: Path, recipe: Path):
        self.dir = recipe.parent
        # src/engine -> "engine", src/apps/cooker -> "apps/cooker"; templates/x -> "templates/x"
        relative = self.dir.relative_to(root).as_posix()
        self.name = relative.removeprefix("src/")
        self.home = relative  # where its files are, from the root
        self.recipe = recipe
        text = recipe.read_text()
        self.problems: list[str] = []
        self.nodes = self._array(text, "nodes")
        self.externals = self._array(text, "externals")
        # Without the two lists: their entries name nodes, not source paths.
        for name in ("nodes", "externals"):
            text = re.sub(ARRAY.format(name=name), "", text, flags=re.S)
        self.recipe_text = text

    def _array(self, text: str, name: str) -> list[str]:
        match = re.search(ARRAY.format(name=name), text, re.S)
        if match is None:
            raise SystemExit(f"{self.recipe}: no literal `{name}` array (see tools/check_deps.py)")
        body = re.sub(r"//[^\n]*", "", match.group(2))
        values = LITERAL.findall(body)
        if int(match.group(1)) != len(values):
            # std::array<std::string_view, 8> with 7 literals compiles, with an empty 8th entry.
            self.problems.append(f"`{name}` is declared with size {match.group(1)} but lists {len(values)}")
        return values

    @property
    def kind(self) -> str:
        return self.name.split("/")[0]  # engine, apps, libs, templates


def find_nodes(root: Path) -> "list[Node]":
    recipes = sorted((root / "src").rglob("build_recipe.hpp"))
    templates = root / "templates"
    if templates.is_dir():
        for project in sorted(p for p in templates.iterdir() if p.is_dir()):
            for name in ("recipe.hpp", "build.cpp"):
                if (project / name).is_file():
                    recipes.append(project / name)
                    break
    return [Node(root, r) for r in recipes]


def sources(root: Path) -> "list[Path]":
    """Every source file under src/ and templates/, skipping hidden directories (a template's
    own .build/) and test_assets/."""
    found = []
    for top in (root / "src", root / "templates"):
        if not top.is_dir():
            continue
        for path in sorted(top.rglob("*")):
            parts = path.relative_to(top).parts
            if any(part.startswith(".") or part == "test_assets" for part in parts[:-1]):
                continue
            if path.is_file() and path.suffix in SOURCE_SUFFIXES:
                found.append(path)
    return found


def check(root: Path) -> list[str]:
    root = root.resolve()
    src = root / "src"
    templates = root / "templates"
    external = root / "external"
    nodes = {n.name: n for n in find_nodes(root)}
    by_depth = sorted(nodes.values(), key=lambda n: -len(n.name))
    all_externals = sorted(
        {e for n in nodes.values() for e in n.externals}
        | {p.name for p in external.iterdir() if p.is_dir()} if external.is_dir() else set()
    )
    problems: list[str] = []

    def rel(path: Path) -> str:
        return path.relative_to(root).as_posix()

    def owner(path: Path) -> "Node | None":
        for node in by_depth:
            if path == node.dir or node.dir in path.parents:
                return node
        return None

    # The shape of the graph.
    for node in nodes.values():
        problems += [f"{rel(node.recipe)}: {problem}" for problem in node.problems]
        for dep in node.nodes:
            if dep not in nodes:
                problems.append(f"{rel(node.recipe)}: declares unknown node `{dep}`")
            elif node.kind == "engine":
                problems.append(f"{rel(node.recipe)}: the engine depends on no node, but declares `{dep}`")
            elif nodes[dep].kind == "apps":
                problems.append(f"{rel(node.recipe)}: `{node.name}` declares the app `{dep}`; nothing depends on an app")
            elif nodes[dep].kind == "templates":
                problems.append(f"{rel(node.recipe)}: `{node.name}` declares the template `{dep}`; nothing depends on a template")
            elif dep == node.name:
                problems.append(f"{rel(node.recipe)}: declares itself")
        for ext in node.externals:
            if not (external / ext).is_dir():
                problems.append(f"{rel(node.recipe)}: declares external `{ext}`, which is not a directory under external/")
        for literal in LITERAL.findall(node.recipe_text):
            inside = literal == node.home or literal.startswith(f"{node.home}/")
            # A template's own paths may be relative to its own root (a game's "src/main.cpp"):
            # only repo paths into templates/ say anything there.
            repo_path = literal.startswith("templates/") or (literal.startswith("src/") and node.kind != "templates")
            if repo_path and not inside:
                problems.append(f"{rel(node.recipe)}: source path `{literal}` is outside the node")

    # Every include.
    for path in sources(root):
        node = owner(path)
        if node is None:
            problems.append(f"{rel(path)}: belongs to no node (no build_recipe.hpp above it under src/, no recipe.hpp for its templates/ project)")
            continue
        allowed_nodes = {node.name, *node.nodes}
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            match = INCLUDE.match(line)
            if match is None:
                continue
            quote, name = match.groups()
            where = f"{rel(path)}:{number}"
            target = None
            if quote == '"' and (path.parent / name).exists():
                target = (path.parent / name).resolve()
            elif (src / name).exists():
                target = (src / name).resolve()
            elif (templates / name).exists():
                target = (templates / name).resolve()  # a template's own <sandboxes/...>
            in_tree = target is not None and any(target == top or top in target.parents for top in (src, templates))
            if in_tree:
                to = owner(target)
                if to is None:
                    problems.append(f"{where}: includes {name}, which belongs to no node")
                elif to.name not in allowed_nodes:
                    problems.append(f"{where}: {node.name} -> {to.name} ({name}), not declared in {rel(node.recipe)}")
                continue
            if target is not None:
                continue  # a relative include of something outside src/ and templates/: not a node edge
            if any((external / ext / name).exists() for ext in node.externals):
                continue
            found = next((ext for ext in all_externals if (external / ext / name).exists()), None)
            if found is not None:
                problems.append(f"{where}: {node.name} -> external/{found} ({name}), not declared in {rel(node.recipe)}")
    return problems


def self_test() -> int:
    files = {
        "external/good/good.h": "",
        "external/bad/bad.h": "",
        "src/engine/build_recipe.hpp": 'static constexpr std::array<std::string_view, 0> nodes = {};\n'
        'static constexpr std::array<std::string_view, 1> externals = {"good"};\n'
        'auto x = "src/engine/a.cpp"; auto y = "src/apps/a/main.cpp";\n',
        "src/engine/a.hpp": "#include <vector>\n#include <good.h>\n#include \"b.hpp\"\n#include <engine/b.hpp>\n",
        "src/engine/b.hpp": "#include <apps/a/main.hpp>\n#include \"../apps/a/main.hpp\"\n#include <bad.h>\n",
        "src/apps/a/build_recipe.hpp": 'static constexpr std::array<std::string_view, 2> nodes = {"engine", "apps/b"};\n'
        'static constexpr std::array<std::string_view, 0> externals = {};\n',
        "src/apps/a/main.hpp": "#include <engine/a.hpp>\n#include <apps/b/b.hpp>\n#include <good.h>\n",
        "src/apps/b/build_recipe.hpp": 'static constexpr std::array<std::string_view, 1> nodes = {"engine"};\n'
        'static constexpr std::array<std::string_view, 2> externals = {"good"};\n',
        "src/apps/b/b.hpp": "#include <engine/a.hpp>\n#include <apps/a/main.hpp>\n",
        "src/stray/stray.cpp": "",
        "src/libs/l/build_recipe.hpp": 'static constexpr std::array<std::string_view, 1> nodes = {"templates/t"};\n'
        'static constexpr std::array<std::string_view, 0> externals = {};\n',
        "templates/t/recipe.hpp": 'static constexpr std::array<std::string_view, 1> nodes = {"engine"};\n'
        'static constexpr std::array<std::string_view, 0> externals = {};\n'
        'auto x = "templates/t"; auto y = "templates/t/a.cpp"; auto z = "templates/u/b.cpp";\n',
        "templates/t/a.cpp": "#include <t/util.hpp>\n#include <engine/a.hpp>\n#include \"util.hpp\"\n#include <apps/a/main.hpp>\n",
        "templates/t/util.hpp": "",
        "templates/t/.build/generated.cpp": "#include <apps/a/main.hpp>\n",
        "templates/stray/x.cpp": "",
        "templates/g/build.cpp": 'static constexpr std::array<std::string_view, 1> nodes = {"engine"};\n'
        'static constexpr std::array<std::string_view, 0> externals = {};\n'
        'auto s = "src/main.cpp";\n',
        "templates/g/src/main.cpp": "#include <engine/a.hpp>\n#include <bad.h>\n",
    }
    expected = {
        "src/apps/a/build_recipe.hpp: `apps/a` declares the app `apps/b`; nothing depends on an app",
        "src/engine/build_recipe.hpp: source path `src/apps/a/main.cpp` is outside the node",
        "src/engine/b.hpp:1: engine -> apps/a (apps/a/main.hpp), not declared in src/engine/build_recipe.hpp",
        "src/engine/b.hpp:2: engine -> apps/a (../apps/a/main.hpp), not declared in src/engine/build_recipe.hpp",
        "src/engine/b.hpp:3: engine -> external/bad (bad.h), not declared in src/engine/build_recipe.hpp",
        "src/apps/a/main.hpp:3: apps/a -> external/good (good.h), not declared in src/apps/a/build_recipe.hpp",
        "src/apps/b/b.hpp:2: apps/b -> apps/a (apps/a/main.hpp), not declared in src/apps/b/build_recipe.hpp",
        "src/apps/b/build_recipe.hpp: `externals` is declared with size 2 but lists 1",
        "src/stray/stray.cpp: belongs to no node (no build_recipe.hpp above it under src/, no recipe.hpp for its templates/ project)",
        "src/libs/l/build_recipe.hpp: `libs/l` declares the template `templates/t`; nothing depends on a template",
        "templates/t/recipe.hpp: source path `templates/u/b.cpp` is outside the node",
        "templates/t/a.cpp:4: templates/t -> apps/a (apps/a/main.hpp), not declared in templates/t/recipe.hpp",
        "templates/g/src/main.cpp:2: templates/g -> external/bad (bad.h), not declared in templates/g/build.cpp",
        "templates/stray/x.cpp: belongs to no node (no build_recipe.hpp above it under src/, no recipe.hpp for its templates/ project)",
    }
    with tempfile.TemporaryDirectory() as tmp:
        for name, text in files.items():
            path = Path(tmp) / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        found = set(check(Path(tmp)))
    missed, extra = expected - found, found - expected
    for problem in sorted(missed):
        print(f"self-test: not caught: {problem}")
    for problem in sorted(extra):
        print(f"self-test: unexpected: {problem}")
    if missed or extra:
        return 1
    print(f"check_deps self-test: all {len(expected)} planted violations caught, nothing else")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()
    root = Path(__file__).resolve().parent.parent
    problems = check(root)
    for problem in problems:
        print(problem)
    if problems:
        print(f"check_deps: {len(problems)} problem(s); see AGENTS.md, \"The dependency rule\"")
        return 1
    nodes = sorted(n.name for n in find_nodes(root.resolve()))
    print(f"check_deps: {len(nodes)} node(s) ({', '.join(nodes)}), every include declared")
    return 0


if __name__ == "__main__":
    sys.exit(main())
