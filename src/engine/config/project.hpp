#pragma once

// A game's project file: one YAML file of sections, each read into a struct generated from IDL
// (the engine's in config/schema/engine.idl, a game's in its own schemas). A profile overlays
// the file, and --set overlays single keys last. See src/engine/docs/config/project.html.
//
//   assets:                       # a section: project.section<engine::Assets>("assets")
//     memory_budget_mb: 1024
//   profiles:
//     low_memory:                 # --profile low_memory
//       assets: { memory_budget_mb: 128 }

#include <engine/config/schema.hpp>

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace config {

// Which file to read, and what to put over it.
struct ProjectOptions {
        std::filesystem::path file;    // empty: no file, every section is its defaults
        std::string profile;           // a key under profiles:, overlaid on the file; empty: none
        std::vector<std::string> sets; // "assets.hot_reload=true": applied last, in order
        bool log = true;               // log each error as it's found; false: the caller prints errors()
};

// What a command line says about the project, and what it leaves for the program.
struct ProjectArguments {
        ProjectOptions options;
        std::vector<char*> rest; // argv without the project's flags: argv[0] first, null-terminated
        Errors errors;           // a flag without its value
};

class Project {
    public:
        // Takes the project's flags out of a command line:
        //   --project <file>       the project file
        //   --profile <name>       a profile (GAMEENGINE_PROFILE otherwise)
        //   --set <key.path=value> one key, after the profile; repeatable
        // Without --project the file is found from baked, the path the program's build gave it:
        // a file of the same name next to the executable first (a packaged game), then baked
        // itself. Both empty: no project. Never searches up the directory tree.
        static ProjectArguments parseArguments(int argc, char** argv, const std::filesystem::path& baked);

        // No file: every section reads as its defaults.
        Project() = default;
        // Reads options.file (a missing or broken file is an error, and reads as empty).
        explicit Project(const ProjectOptions& options);

        const std::filesystem::path& file() const { return file_; }
        // What relative paths in the file are relative to: the file's directory.
        std::filesystem::path root() const { return file_.empty() ? std::filesystem::path() : file_.parent_path(); }
        const std::string& profile() const { return profile_; }
        // Every problem so far: the file's, the profile's, and those of each section read.
        const Errors& errors() const { return errors_; }

        // A problem a reader found beyond the schema's types and ranges (a pattern that can't
        // work, two settings that contradict each other), at the key path `path`. Added to
        // errors() and logged, once.
        void report(std::string path, std::string message) const;

        // The section `name`, read into T: its defaults, then the file, the profile and each
        // --set over them. Errors are added to errors() (each once, however often the section
        // is read) and logged. An absent section is T's defaults; a key inside it that T
        // doesn't have is an error. Sections no one reads are someone else's (a tool's).
        template <class T>
        T section(std::string_view name) const {
            T out{};
            Errors found;
            forEachLayer(name, [&](const Document& document, ryml::ConstNodeRef node) {
                Reader reader(document, found);
                auto scope = reader.enter(name);
                read(reader, node, out);
            });
            addNew(found);
            return out;
        }

        // The profiles the file defines (keys under profiles:), in file order.
        std::vector<std::string> profiles() const;

        // Reports, into errors(), each top-level key of the file, the chosen profile and the
        // --set layers that isn't in `known` (or `profiles`): a section this program can't read.
        // A game reads only its own sections, so only a program that knows them all calls this --
        // the packager's check, with config::sections().
        void checkSectionNames(std::span<const std::string_view> known) const;

    private:
        // Calls visit for each layer that has the section, base file first.
        void forEachLayer(std::string_view name, const std::function<void(const Document&, ryml::ConstNodeRef)>& visit) const;
        // Adds the errors not already in errors_, and logs them.
        void addNew(const Errors& found) const;

        std::filesystem::path file_;
        std::string profile_;
        bool log_ = true;
        std::vector<Document> layers_; // the file (if any), then one per --set
        mutable Errors errors_;
};

} // namespace config
