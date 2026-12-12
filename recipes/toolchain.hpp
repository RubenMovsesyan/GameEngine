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

        // From the environment, as ./check sets it:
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

        // fromEnvironment(), then the command line on top (it wins):
        //   --debug               -O0
        //   --sanitize address    ASan + UBSan     (thread: ThreadSanitizer, none: off)
        // Read straight from argv because the build directory depends on it and has to be known
        // before Build is constructed. Call defineArgs() on the Build afterwards, so it knows
        // these flags (and that --debug takes no value) when it finds the target's name.
        static Toolchain fromArguments(int argc, char** argv) {
            Toolchain toolchain = fromEnvironment();
            for (int i = 1; i < argc; ++i) {
                const std::string_view arg = argv[i];
                if (arg == "--debug") {
                    toolchain.optimize = false;
                } else if (arg == "--sanitize" && i + 1 < argc) {
                    const std::string_view kind = argv[++i];
                    toolchain.sanitize = kind == "thread" ? "-fsanitize=thread" : kind == "none" ? "" : "-fsanitize=address,undefined";
                }
            }
            return toolchain;
        }

        static void defineArgs(Build& build) {
            build.defineArg<bool>("debug");
            build.defineArg<std::string>("sanitize");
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
