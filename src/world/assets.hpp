#pragma once

#include <scene/model.hpp>

#include <vector>

namespace world {

// Index into Assets. Assets are append-only, so an id stays valid for the Assets' lifetime.
struct ModelId {
    u32 index = 0;
    bool operator==(const ModelId&) const = default;
};

// Owns loaded model assets. Entities reference them by ModelId, so one asset backs any
// number of entities. Holds sokol handles -- destroy before sg_shutdown().
class Assets {
    public:
        ModelId add(scene::Model model);
        const scene::Model& model(ModelId id) const { return m_models[id.index]; }
        u32 count() const { return static_cast<u32>(m_models.size()); }

    private:
        std::vector<scene::Model> m_models;
};

} // namespace world
