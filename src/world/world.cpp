#include <world/world.hpp>

#include <rlog.h>

#include <cassert>

namespace world {

Entity World::create(const Transform& local) {
    u32 index = 0;
    if (!m_free.empty()) {
        index = m_free.back();
        m_free.pop_back();
    } else {
        index = static_cast<u32>(m_slots.size());
        m_slots.emplace_back();
    }
    Slot& s = m_slots[index];
    s.alive = true;
    s.local = local;
    s.parent.reset();
    s.model.reset();
    s.world = compose(local);
    s.stamp = 0;
    m_alive++;
    return Entity{index, s.generation};
}

bool World::valid(Entity e) const {
    return e.index < m_slots.size() && m_slots[e.index].alive && m_slots[e.index].generation == e.generation;
}

void World::destroy(Entity e) {
    if (!valid(e)) {
        return;
    }
    // Children first. O(n) scan per destroyed entity; fine until a child list is worth keeping.
    for (u32 i = 0; i < m_slots.size(); i++) {
        const Slot& s = m_slots[i];
        if (s.alive && s.parent && *s.parent == e) {
            destroy(Entity{i, s.generation});
        }
    }
    Slot& s = m_slots[e.index];
    s.alive = false;
    s.generation++;
    m_free.push_back(e.index);
    m_alive--;
}

Transform& World::transform(Entity e) {
    assert(valid(e));
    return m_slots[e.index].local;
}

const Transform& World::transform(Entity e) const {
    assert(valid(e));
    return m_slots[e.index].local;
}

bool World::isDescendantOf(Entity e, Entity ancestor) const {
    std::optional<Entity> cur = e;
    while (cur && valid(*cur)) {
        if (*cur == ancestor) {
            return true;
        }
        cur = m_slots[cur->index].parent;
    }
    return false;
}

void World::setParent(Entity child, std::optional<Entity> parent) {
    if (!valid(child)) {
        RLOG(LL_WARN, "World::setParent: invalid child");
        return;
    }
    if (parent) {
        if (!valid(*parent)) {
            RLOG(LL_WARN, "World::setParent: invalid parent");
            return;
        }
        if (isDescendantOf(*parent, child)) {
            RLOG(LL_WARN, "World::setParent: rejected, would create a cycle");
            return;
        }
    }
    m_slots[child.index].parent = parent;
}

std::optional<Entity> World::parent(Entity e) const {
    return valid(e) ? m_slots[e.index].parent : std::nullopt;
}

void World::setModel(Entity e, std::optional<ModelId> model) {
    if (valid(e)) {
        m_slots[e.index].model = model;
    }
}

std::optional<ModelId> World::model(Entity e) const {
    return valid(e) ? m_slots[e.index].model : std::nullopt;
}

const Eigen::Matrix4f& World::resolve(u32 index) {
    Slot& s = m_slots[index];
    if (s.stamp == m_stamp) {
        return s.world;
    }
    // Recursion depth = hierarchy depth. A parent destroyed out from under a child can't
    // happen (destroy() takes the subtree), but treat a stale link as a root anyway.
    if (s.parent && valid(*s.parent)) {
        s.world = resolve(s.parent->index) * compose(s.local);
    } else {
        s.world = compose(s.local);
    }
    s.stamp = m_stamp;
    return s.world;
}

void World::updateWorldMatrices() {
    m_stamp++;
    for (u32 i = 0; i < m_slots.size(); i++) {
        if (m_slots[i].alive) {
            resolve(i);
        }
    }
}

const Eigen::Matrix4f& World::worldMatrix(Entity e) const {
    assert(valid(e));
    return m_slots[e.index].world;
}

} // namespace world
