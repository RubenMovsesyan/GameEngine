#include <engine/assets/asset_names.hpp>

#include <idl/engine.hpp>

#include <algorithm>
#include <array>
#include <system_error>
#include <vector>

namespace assets {

namespace {

constexpr std::array<std::string_view, 6> kTokens = {"path", "dir", "file", "stem", "ext", "variant"};

// The pattern's parts: literal text, and tokens (kept without their braces, is_token set).
struct Part {
        std::string text;
        bool is_token = false;
};

std::expected<std::vector<Part>, std::string> split(std::string_view pattern) {
    std::vector<Part> parts;
    std::size_t at = 0;
    while (at < pattern.size()) {
        const std::size_t open = pattern.find('{', at);
        const std::size_t close_before = pattern.find('}', at);
        if (close_before < open) {
            return std::unexpected("a `}` with no `{` before it");
        }
        if (open == std::string_view::npos) {
            parts.push_back({std::string(pattern.substr(at)), false});
            break;
        }
        if (open > at) {
            parts.push_back({std::string(pattern.substr(at, open - at)), false});
        }
        const std::size_t close = pattern.find('}', open);
        if (close == std::string_view::npos) {
            return std::unexpected("a `{` with no `}` after it");
        }
        const std::string_view token = pattern.substr(open + 1, close - open - 1);
        if (std::find(kTokens.begin(), kTokens.end(), token) == kTokens.end()) {
            std::string known;
            for (const std::string_view name : kTokens) {
                known += (known.empty() ? "{" : ", {") + std::string(name) + "}";
            }
            return std::unexpected("unknown `{" + std::string(token) + "}` (known: " + known + ")");
        }
        parts.push_back({std::string(token), true});
        at = close + 1;
    }
    return parts;
}

// "a//b/./c/" -> "a/b/c"; nullopt when a part is ".." (it would leave the directory) or nothing
// is left.
std::optional<std::filesystem::path> collapse(std::string_view text) {
    std::filesystem::path out;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t slash = std::min(text.find('/', at), text.size());
        const std::string_view part = text.substr(at, slash - at);
        if (part == "..") {
            return std::nullopt;
        }
        if (!part.empty() && part != ".") {
            out /= std::string(part);
        }
        at = slash + 1;
    }
    if (out.empty()) {
        return std::nullopt;
    }
    return out;
}

// Absolute, with symlinks resolved as far as the path exists: AssetLibrary keys files by their
// canonical path, so a source root reached through a symlink must compare equal to it.
std::filesystem::path absoluteNormal(const std::filesystem::path& path) {
    std::error_code error;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(std::filesystem::absolute(path, error), error);
    return (error ? path : canonical).lexically_normal();
}

} // namespace

AssetNames::AssetNames() = default;

std::expected<AssetNames, std::string> AssetNames::make(Layout layout) {
    const auto parts = split(layout.cooked_name);
    if (!parts) {
        return std::unexpected(parts.error());
    }
    bool variant = false;
    for (const Part& part : *parts) {
        variant = variant || (part.is_token && part.text == "variant");
    }
    if (!variant) {
        return std::unexpected("must contain {variant}: a source cooks to one file per variant (srgb, linear)");
    }
    AssetNames names(std::move(layout));
    if (!names.cooked("d/n.e", "v")) {
        return std::unexpected("names no file inside the cooked directory (a `..` part, or nothing at all)");
    }
    return names;
}

std::expected<AssetNames, std::string> AssetNames::fromSection(const engine::Assets& section, const std::filesystem::path& root) {
    // Absolute now, so a later change of working directory can't move them.
    std::error_code error;
    const auto absolute = [&](const std::filesystem::path& path) { return std::filesystem::absolute(path, error).lexically_normal(); };
    return make({
        .source_root = absolute(root / section.source),
        .cooked_root = absolute(root / section.cooked.dir),
        .cooked_name = section.cooked.name,
    });
}

std::filesystem::path AssetNames::source(const std::filesystem::path& name) const {
    if (name.is_absolute() || layout_.source_root.empty()) {
        return name.lexically_normal();
    }
    return (layout_.source_root / name).lexically_normal();
}

std::optional<std::filesystem::path> AssetNames::name(const std::filesystem::path& file) const {
    const std::filesystem::path relative = absoluteNormal(file).lexically_relative(absoluteNormal(layout_.source_root));
    if (relative.empty() || *relative.begin() == "..") {
        return std::nullopt;
    }
    return relative;
}

std::optional<std::filesystem::path> AssetNames::cooked(const std::filesystem::path& name, std::string_view variant) const {
    std::filesystem::path relative;
    if (name.is_absolute()) {
        const auto inside = this->name(name);
        if (!inside) {
            return std::nullopt;
        }
        relative = *inside;
    } else {
        relative = name.lexically_normal();
        if (relative.empty() || *relative.begin() == "..") {
            return std::nullopt;
        }
    }
    const auto parts = split(layout_.cooked_name);
    if (!parts) {
        return std::nullopt;
    }
    const std::string extension = relative.extension().string();
    std::string text;
    for (const Part& part : *parts) {
        if (!part.is_token) {
            text += part.text;
        } else if (part.text == "path") {
            text += relative.generic_string();
        } else if (part.text == "dir") {
            text += relative.parent_path().generic_string();
        } else if (part.text == "file") {
            text += relative.filename().string();
        } else if (part.text == "stem") {
            text += relative.stem().string();
        } else if (part.text == "ext") {
            text += extension.empty() ? std::string() : extension.substr(1);
        } else {
            text += variant;
        }
    }
    const auto collapsed = collapse(text);
    if (!collapsed) {
        return std::nullopt;
    }
    return (layout_.cooked_root / *collapsed).lexically_normal();
}

} // namespace assets
