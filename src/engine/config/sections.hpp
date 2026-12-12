#pragma once

// Every top-level section of the project file that this program knows: one per field of each
// `Sections` struct in the schemas linked into it (engine.idl's, and a game's own). The code
// tools/idl generates registers them when the program starts, so a tool that links a game's
// generated schema code -- the packager -- can check the game's sections without knowing them.
// See docs/config/schema.html#sections.

#include <engine/config/schema.hpp>

#include <span>
#include <string_view>

namespace config {

class Project;

struct SectionInfo {
        std::string_view name;            // the key: "assets"
        const StructInfo* type = nullptr; // its struct: engine::Assets
        // Reads the section from the project (defaults, the file, the profile, --set), so any
        // error lands in project.errors().
        void (*read)(const Project& project) = nullptr;
        // Writes the section as the project reads it (every layer merged, every key) into
        // node, which becomes a map: what the packager writes into a packaged game.
        void (*write)(const Project& project, ryml::NodeRef node) = nullptr;
};

// Called by generated code, before main(). A name registered twice keeps the first; the
// second is listed by duplicateSections().
void registerSection(SectionInfo section);

// Every section registered, in registration order.
std::span<const SectionInfo> sections();
// A name two schemas both declare (each would read the same key differently).
std::span<const SectionInfo> duplicateSections();

} // namespace config
