#pragma once

// The flags every component compiles and links with: the engine, its libraries, the apps, a
// game. One Toolchain per build, so an ASan build sanitizes the libraries too and everything
// linked together agrees on the ABI.
//
// Include the caller's buildcpp/build.hpp (and buildcpp/cuda.hpp) before this recipe. A recipe
// must not pull in its own nested copy of buildcpp.

#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace gameengine {

struct Toolchain {
        // false: -O0. Asserts stay on either way.
        bool optimize = true;
        // Compile and link flags: "-fsanitize=address,undefined" (ASan + UBSan) or
        // "-fsanitize=thread" (TSan). Empty = none.
        std::string sanitize;
        // The CUDA toolkit, when there is one (buildcpp::cuda::find()). Only code that asks for
        // it uses it: the engine's interop layer, the CUDA sandboxes.
        std::optional<buildcpp::cuda::Toolkit> cuda;

        // C++23, optimization, debug info and sanitizers, on a group that compiles or links.
        void apply(BuildGroup& group) const {
            group.addCompileFlag("-std=c++23");
            if (optimize) {
                group.addCompileFlag("-O2");
            }
            group.addCompileFlag("-g");
            if (!sanitize.empty()) {
                for (const std::string& flag : {sanitize, std::string("-fno-omit-frame-pointer")}) {
                    group.addCompileFlag(flag);
                    group.addLinkFlag(flag);
                }
            }
            group.addLinkFlag("-std=c++23");
        }

        // From the environment, as ./build and ./check set it:
        //   GAMEENGINE_DEBUG=1          -O0 (optimize = false)
        //   GAMEENGINE_SANITIZE=1       ASan + UBSan
        //   GAMEENGINE_SANITIZE=thread  ThreadSanitizer
        // `cuda` is left for the caller: finding the toolkit is the caller's choice.
        static Toolchain fromEnvironment() {
            Toolchain toolchain;
            toolchain.optimize = std::getenv("GAMEENGINE_DEBUG") == nullptr;
            if (const char* sanitize = std::getenv("GAMEENGINE_SANITIZE"); sanitize != nullptr) {
                toolchain.sanitize = std::string_view(sanitize) == "thread" ? "-fsanitize=thread" : "-fsanitize=address,undefined";
            }
            return toolchain;
        }

        // Where a build with this toolchain goes, so switching sanitizers rebuilds nothing:
        // .build, .build-asan or .build-tsan.
        std::string buildDir() const {
            if (sanitize.empty()) {
                return ".build";
            }
            return sanitize == "-fsanitize=thread" ? ".build-tsan" : ".build-asan";
        }
};

} // namespace gameengine
