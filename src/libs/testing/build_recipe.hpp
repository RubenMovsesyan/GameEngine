#pragma once

// The testing lib node: code shared by tests in more than one place (AGENTS.md here). Header
// only, so there is nothing to build: a node or project that uses it adds its include view,
// gameengine::nodeIncludeView(component, "libs/testing"), and writes
// #include <libs/testing/...>.
#include <array>
#include <string_view>

namespace testing_lib {
struct Testing {
        // What this node may use (tools/check_deps.py reads these two lists; keep them literal).
        static constexpr std::array<std::string_view, 0> nodes = {};
        static constexpr std::array<std::string_view, 1> externals = {"devtools"};
};
} // namespace testing_lib
