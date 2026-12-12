#include <engine/config/project.hpp>

#include <rlog.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <system_error>

namespace config {

namespace {

std::filesystem::path executableDirectory() {
    std::error_code error;
    const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path() : exe.parent_path();
}

// "assets.memory_budget_mb=1024" as YAML:
//   assets:
//     memory_budget_mb: 1024
// so the value is read like one in the file (a list is "[a, b]"). Empty on a malformed key.
std::string setAsYaml(std::string_view set) {
    const std::size_t equals = set.find('=');
    if (equals == std::string_view::npos || equals == 0) {
        return {};
    }
    const std::string_view path = set.substr(0, equals);
    std::string yaml;
    std::string indent;
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = path.find('.', start);
        const std::string_view key = path.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
        if (key.empty()) {
            return {};
        }
        yaml += indent + std::string(key) + ":";
        if (dot == std::string_view::npos) {
            break;
        }
        yaml += "\n";
        indent += "  ";
        start = dot + 1;
    }
    return yaml + " " + std::string(set.substr(equals + 1)) + "\n";
}

ryml::ConstNodeRef child(ryml::ConstNodeRef node, std::string_view key) {
    if (node.invalid() || !node.is_map()) {
        return {};
    }
    return node.find_child(ryml::csubstr(key.data(), key.size()));
}

} // namespace

ProjectArguments Project::parseArguments(int argc, char** argv, const std::filesystem::path& baked) {
    ProjectArguments out;
    if (const char* profile = std::getenv("GAMEENGINE_PROFILE"); profile != nullptr) {
        out.options.profile = profile;
    }
    std::filesystem::path given;
    for (int i = 0; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool takes_value = arg == "--project" || arg == "--profile" || arg == "--set";
        if (i == 0 || !takes_value) {
            out.rest.push_back(argv[i]);
            continue;
        }
        if (i + 1 >= argc) {
            out.errors.add({"", 0, 0, "", std::string(arg) + " needs a value"});
            continue;
        }
        const char* value = argv[++i];
        if (arg == "--project") {
            given = value;
        } else if (arg == "--profile") {
            out.options.profile = value;
        } else {
            out.options.sets.emplace_back(value);
        }
    }
    out.rest.push_back(nullptr);

    if (!given.empty()) {
        out.options.file = given;
    } else if (!baked.empty()) {
        const std::filesystem::path beside = executableDirectory() / baked.filename();
        out.options.file = !executableDirectory().empty() && std::filesystem::is_regular_file(beside) ? beside : baked;
    }
    return out;
}

Project::Project(const ProjectOptions& options) : file_(options.file), profile_(options.profile), log_(options.log) {
    if (!file_.empty()) {
        layers_.push_back(Document::load(file_, errors_));
        const ryml::ConstNodeRef root = layers_.front().root();
        if (!root.is_map()) {
            errors_.add({file_.string(), 1, 1, "", "a project file is a map of sections"});
        }
    }
    if (!profile_.empty()) {
        const ryml::ConstNodeRef profiles = layers_.empty() ? ryml::ConstNodeRef() : child(layers_.front().root(), "profiles");
        if (child(profiles, profile_).invalid()) {
            std::string message = "no profile `" + profile_ + "` in " + (file_.empty() ? std::string("(no project file)") : file_.string());
            if (!profiles.invalid() && profiles.is_map() && profiles.num_children() > 0) {
                message += " (it has:";
                for (const ryml::ConstNodeRef profile : profiles.children()) {
                    message += " " + std::string(profile.key().str, profile.key().len);
                }
                message += ")";
            }
            errors_.add({"", 0, 0, "", std::move(message)});
        } else if (!child(profiles, profile_).is_map()) {
            const Location at = layers_.front().location(child(profiles, profile_));
            errors_.add({file_.string(), at.line, at.column, "profiles." + profile_, "a profile is a map of sections"});
        }
    }
    for (const std::string& set : options.sets) {
        const std::string yaml = setAsYaml(set);
        if (yaml.empty()) {
            errors_.add({"--set " + set, 0, 0, "", "expected key.path=value, as in --set assets.hot_reload=true"});
            continue;
        }
        layers_.push_back(Document::parse("--set " + set, yaml, errors_, /*positions=*/false));
    }
    for (const Error& error : errors_.list()) {
        if (log_) {
            RLOG(LL_ERROR, "config: %s", error.format().c_str());
        }
    }
}

void Project::forEachLayer(std::string_view name, const std::function<void(const Document&, ryml::ConstNodeRef)>& visit) const {
    if (layers_.empty()) {
        return;
    }
    std::size_t first_set = 0;
    if (!file_.empty()) {
        first_set = 1;
        const Document& file = layers_.front();
        if (const ryml::ConstNodeRef node = child(file.root(), name); !node.invalid()) {
            visit(file, node);
        }
        if (!profile_.empty()) {
            if (const ryml::ConstNodeRef node = child(child(child(file.root(), "profiles"), profile_), name); !node.invalid()) {
                visit(file, node);
            }
        }
    }
    for (std::size_t i = first_set; i < layers_.size(); ++i) {
        if (const ryml::ConstNodeRef node = child(layers_[i].root(), name); !node.invalid()) {
            visit(layers_[i], node);
        }
    }
}

std::vector<std::string> Project::profiles() const {
    std::vector<std::string> names;
    if (file_.empty() || layers_.empty()) {
        return names;
    }
    const ryml::ConstNodeRef profiles = child(layers_.front().root(), "profiles");
    if (!profiles.invalid() && profiles.is_map()) {
        for (const ryml::ConstNodeRef profile : profiles.children()) {
            names.emplace_back(profile.key().str, profile.key().len);
        }
    }
    return names;
}

void Project::checkSectionNames(std::span<const std::string_view> known) const {
    std::string list;
    for (const std::string_view name : known) {
        list += (list.empty() ? "" : ", ") + std::string(name);
    }
    Errors found;
    const auto check = [&](const Document& document, ryml::ConstNodeRef map, bool top) {
        if (map.invalid() || !map.is_map()) {
            return;
        }
        for (const ryml::ConstNodeRef node : map.children()) {
            const std::string_view key(node.key().str, node.key().len);
            if ((top && key == "profiles") || std::ranges::find(known, key) != known.end()) {
                continue;
            }
            const Location at = document.location(node);
            found.add({document.file(), at.line, at.column, std::string(key), "no schema in this program defines a section `" + std::string(key) + "` (it knows: " + list + ")"});
        }
    };
    if (layers_.empty()) {
        return;
    }
    std::size_t first_set = 0;
    if (!file_.empty()) {
        first_set = 1;
        check(layers_.front(), layers_.front().root(), true);
        if (!profile_.empty()) {
            check(layers_.front(), child(child(layers_.front().root(), "profiles"), profile_), false);
        }
    }
    for (std::size_t i = first_set; i < layers_.size(); ++i) {
        check(layers_[i], layers_[i].root(), false);
    }
    addNew(found);
}

void Project::report(std::string path, std::string message) const {
    Errors found;
    found.add({file_.string(), 0, 0, std::move(path), std::move(message)});
    addNew(found);
}

void Project::addNew(const Errors& found) const {
    for (const Error& error : found.list()) {
        const std::string text = error.format();
        bool known = false;
        for (const Error& existing : errors_.list()) {
            known = known || existing.format() == text;
        }
        if (!known) {
            if (log_) {
                RLOG(LL_ERROR, "config: %s", text.c_str());
            }
            errors_.add(error);
        }
    }
}

} // namespace config
