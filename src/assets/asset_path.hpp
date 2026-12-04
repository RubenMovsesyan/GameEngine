#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace assets {

// A file, plus an optional label naming something inside it: "car.glb#mesh/0/0".
struct AssetPath {
        std::filesystem::path file;
        std::string label;

        AssetPath() = default;
        // Strings are split at the last '#'; a filesystem::path never is.
        AssetPath(const char* text) : AssetPath(std::string_view(text)) {}
        AssetPath(const std::string& text) : AssetPath(std::string_view(text)) {}
        AssetPath(std::string_view text) {
            const auto hash = text.rfind('#');
            file = text.substr(0, hash);
            label = hash == std::string_view::npos ? std::string{} : std::string(text.substr(hash + 1));
        }
        AssetPath(std::filesystem::path f, std::string l = {}) : file(std::move(f)), label(std::move(l)) {}

        std::string display() const { return label.empty() ? file.string() : file.string() + "#" + label; }
};

} // namespace assets
