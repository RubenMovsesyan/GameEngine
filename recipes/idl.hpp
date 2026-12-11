#pragma once

// Config schemas (.idl) into C++, for any component: the engine's, a game's, a tool's.
// Include buildcpp first.
//
//   const auto schemas = gameengine::idl(component, group, {
//       .engine = component.source("."),                  // or "external/GameEngine"
//       .schemas = {component.source("schema/game.idl")},
//   });
//   binary.depends_on(schemas.objects)...
//
// Runs tools/idl/gen_cpp.py at configure time, for each schema, into
// <component build dir>/idl/idl/<stem>.{hpp,cpp}; puts <component build dir>/idl on the group's
// include path, so code includes <idl/<stem>.hpp>; and adds an object task per generated .cpp.
// The generator rewrites a file only when its contents change, so it runs on every build and
// recompiles nothing that didn't change. A schema error stops the build with the file and line.
// The generated code needs the engine (src/engine/config/schema.hpp): use the engine's Exports
// on the group too. Needs python3.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace gameengine {

struct IdlOptions {
        std::filesystem::path engine;               // the engine's root: tools/idl/ is here
        std::vector<std::filesystem::path> schemas; // .idl files
        std::vector<std::filesystem::path> include_dirs = {}; // where #include <x.idl> looks
};

struct IdlOutputs {
        std::vector<Task*> objects; // one per schema: link them into whatever uses the schema
};

inline IdlOutputs idl(Component& component, BuildGroup& group, const IdlOptions& options) {
    const std::filesystem::path root = component.buildDir() / "idl";
    const std::filesystem::path out = root / "idl";
    group.addInclude(Include<Direct>(root)); // <idl/<stem>.hpp>
    IdlOutputs outputs;
    for (const std::filesystem::path& schema : options.schemas) {
        Command generate({"python3", (options.engine / "tools/idl/gen_cpp.py").string(), schema.string(), "--out", out.string()});
        for (const std::filesystem::path& dir : options.include_dirs) {
            generate.push_back(std::string("-I"));
            generate.push_back(dir.string());
        }
        const CommandOutput result = generate.exec();
        if (result.exit_code != 0) {
            std::fprintf(stderr, "%s%s", result.stdout_output.c_str(), result.stderr_output.c_str());
            std::fprintf(stderr, "idl: generating C++ from %s failed\n", schema.string().c_str());
            std::exit(1);
        }
        outputs.objects.push_back(&group.addTask(Output(Object(out / (schema.stem().string() + ".cpp")))));
    }
    return outputs;
}

} // namespace gameengine
