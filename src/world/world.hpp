#pragma once

#include <world/assets.hpp>
#include <world/transform.hpp>

#include <Eigen/Dense>

#include <optional>
#include <vector>

namespace world {

// Generational handle: stays invalid after destroy, even once the slot is reused.
struct Entity {
    u32 index = 0;
    u32 generation = 0;
    bool operator==(const Entity&) const = default;
};

// Entities with local transform, optional parent, optional model. Not thread-safe.
class World {
    public:
        Entity create(const Transform& local = {});
        // Destroys `e` and every descendant. No-op on an invalid handle.
        void destroy(Entity e);
        bool valid(Entity e) const;

        // Mutable local transform -- the decoupling point. Asserts validity.
        Transform& transform(Entity e);
        const Transform& transform(Entity e) const;

        // nullopt detaches; a cycle-forming or invalid parent is rejected (logged, no-op).
        void setParent(Entity child, std::optional<Entity> parent);
        std::optional<Entity> parent(Entity e) const;

        void setModel(Entity e, std::optional<ModelId> model);
        std::optional<ModelId> model(Entity e) const;

        // Once per frame, after transform edits, before reading worldMatrix().
        void updateWorldMatrices();
        // As of the last updateWorldMatrices().
        const Eigen::Matrix4f& worldMatrix(Entity e) const;

        // fn(Entity, ModelId, const Eigen::Matrix4f& world) for every live entity with a model.
        template <typename Fn>
        void forEachModel(Fn&& fn) const {
            for (u32 i = 0; i < m_slots.size(); i++) {
                const Slot& s = m_slots[i];
                if (s.alive && s.model) {
                    fn(Entity{i, s.generation}, *s.model, s.world);
                }
            }
        }

        // fn(Entity) for every live entity, in slot order.
        template <typename Fn>
        void forEach(Fn&& fn) const {
            for (u32 i = 0; i < m_slots.size(); i++) {
                if (m_slots[i].alive) {
                    fn(Entity{i, m_slots[i].generation});
                }
            }
        }

        u32 aliveCount() const { return m_alive; }

    private:
        struct Slot {
            u32 generation = 0;
            bool alive = false;
            Transform local;
            std::optional<Entity> parent;
            std::optional<ModelId> model;
            Eigen::Matrix4f world = Eigen::Matrix4f::Identity();
            u64 stamp = 0; // == m_stamp once `world` is current this update
        };

        const Eigen::Matrix4f& resolve(u32 index);
        bool isDescendantOf(Entity e, Entity ancestor) const;

        std::vector<Slot> m_slots;
        std::vector<u32> m_free;
        u32 m_alive = 0;
        u64 m_stamp = 0;
};

} // namespace world
