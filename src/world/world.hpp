#pragma once

#include <world/assets.hpp>
#include <world/transform.hpp>

#include <Eigen/Dense>

#include <optional>
#include <vector>

namespace world {

// Generational handle. A handle to a destroyed entity stays invalid even after its slot is
// reused: the slot's generation moves on.
struct Entity {
    u32 index = 0;
    u32 generation = 0;
    bool operator==(const Entity&) const = default;
};

// Host-owned table of entities: local transform, optional parent, optional model. The single
// place object placement lives -- physics, UI, or a plugin edit transform(e); rendering reads
// worldMatrix(e) after updateWorldMatrices(). Deliberately not an ECS yet; the API is small so
// the storage can be swapped for one later.
//
// Not thread-safe. Touch from one thread (the frame callback, today).
class World {
    public:
        Entity create(const Transform& local = {});
        // Destroys `e` and every descendant. No-op on an invalid handle.
        void destroy(Entity e);
        bool valid(Entity e) const;

        // Mutable local transform -- the decoupling point. Asserts validity.
        Transform& transform(Entity e);
        const Transform& transform(Entity e) const;

        // nullopt detaches. Rejects (logs, no-op) a parent that is invalid, `child` itself, or a
        // descendant of `child` (would make a cycle). Keeps the child's LOCAL transform, so its
        // world placement changes to follow the new parent.
        void setParent(Entity child, std::optional<Entity> parent);
        std::optional<Entity> parent(Entity e) const;

        void setModel(Entity e, std::optional<ModelId> model);
        std::optional<ModelId> model(Entity e) const;

        // Recomputes every live entity's world matrix (parent_world * compose(local)). Call once
        // per frame after all transform edits, before reading worldMatrix().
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
