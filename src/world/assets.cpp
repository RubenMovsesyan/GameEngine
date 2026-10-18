#include <world/assets.hpp>

namespace world {

ModelId Assets::add(scene::Model model) {
    m_models.push_back(std::move(model));
    return ModelId{static_cast<u32>(m_models.size() - 1)};
}

} // namespace world
