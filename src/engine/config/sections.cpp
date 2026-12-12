#include <engine/config/sections.hpp>

#include <vector>

namespace config {

namespace {

// Function-local: generated code registers from static initializers in other files, whose
// order against this one is unspecified.
std::vector<SectionInfo>& registered() {
    static std::vector<SectionInfo> list;
    return list;
}

std::vector<SectionInfo>& duplicates() {
    static std::vector<SectionInfo> list;
    return list;
}

} // namespace

void registerSection(SectionInfo section) {
    for (const SectionInfo& known : registered()) {
        if (known.name == section.name) {
            duplicates().push_back(section);
            return;
        }
    }
    registered().push_back(section);
}

std::span<const SectionInfo> sections() {
    return registered();
}

std::span<const SectionInfo> duplicateSections() {
    return duplicates();
}

} // namespace config
