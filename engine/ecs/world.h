// =============================================================================
// NEON Engine - Entity Component System world
// =============================================================================
// A sparse-set ECS. Each component type is stored in a packed dense array with
// a sparse index for O(1) lookup. Iteration walks dense arrays (cache-friendly).
// Systems are plain objects invoked by the world each tick.
//
// Views are snapshot-like iteration over the driving component array. Structural
// changes (adding/removing components or destroying entities) during a view are
// not supported; collect work and apply it after iteration instead.
// =============================================================================
#pragma once

#include "ecs/entity.h"
#include "ecs/component.h"
#include "core/neon_assert.h"
#include "core/types.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace neon {
namespace ecs {

class World;

// Type-erased interface used by World to manage component stores opaquely.
struct IComponentStore {
    virtual ~IComponentStore() = default;
    virtual void remove(u32 entity_index) = 0;
    virtual bool has(u32 entity_index) const = 0;
    virtual void clear() = 0;
    virtual usize count() const = 0;
};

template <typename T>
class ComponentStore : public IComponentStore {
public:
    T& add(u32 entity_index, const T& value) {
        if (entity_index >= sparse_.size())
            sparse_.resize(static_cast<usize>(entity_index) + 1, INVALID);
        if (sparse_[entity_index] != INVALID) {
            T& slot = comps_[sparse_[entity_index]];
            slot = value;
            return slot;
        }
        sparse_[entity_index] = static_cast<u32>(dense_.size());
        dense_.push_back(entity_index);
        comps_.push_back(value);
        return comps_.back();
    }

    bool has(u32 entity_index) const override {
        return entity_index < sparse_.size() && sparse_[entity_index] != INVALID;
    }

    T& get(u32 entity_index) {
        NEON_ASSERT(has(entity_index), "component is not attached to entity");
        return comps_[sparse_[entity_index]];
    }

    const T& get(u32 entity_index) const {
        NEON_ASSERT(has(entity_index), "component is not attached to entity");
        return comps_[sparse_[entity_index]];
    }

    void remove(u32 entity_index) override {
        if (!has(entity_index)) return;
        const u32 dense_index = sparse_[entity_index];
        const u32 last_index = static_cast<u32>(dense_.size()) - 1;
        if (dense_index != last_index) {
            dense_[dense_index] = dense_[last_index];
            comps_[dense_index] = std::move(comps_[last_index]);
            sparse_[dense_[dense_index]] = dense_index;
        }
        sparse_[entity_index] = INVALID;
        dense_.pop_back();
        comps_.pop_back();
    }

    void clear() override {
        sparse_.clear();
        dense_.clear();
        comps_.clear();
    }

    usize count() const override { return comps_.size(); }

    const std::vector<u32>& dense() const { return dense_; }
    std::vector<T>& values() { return comps_; }
    const std::vector<T>& values() const { return comps_; }

    static constexpr u32 INVALID = 0xFFFFFFFFu;

private:
    std::vector<u32> sparse_;
    std::vector<u32> dense_;
    std::vector<T> comps_;
};

// A system runs once per world update.
class System {
public:
    virtual ~System() = default;
    virtual void update(World& world, f32 dt) = 0;
    virtual const char* name() const { return "system"; }
};

class World {
public:
    World();
    ~World();

    // Entity lifecycle. Entity handles include a generation so stale handles
    // cannot accidentally access a recycled entity slot.
    Entity create_entity();
    void destroy_entity(Entity e);
    bool is_alive(Entity e) const;
    std::vector<Entity> entities() const;
    // Remove all entities and component stores while retaining systems. Entity
    // generations are retained so stale handles cannot revive after reuse.
    void clear();

    // Component attach / query. Components must be copyable and default
    // constructible when using the default add_component argument.
    template <typename T>
    T& add_component(Entity e, const T& value = T{}) {
        NEON_ASSERT(is_alive(e), "cannot add a component to a dead entity");
        auto* store = get_store<T>(true);
        return store->add(e.index(), value);
    }

    template <typename T>
    bool has_component(Entity e) const {
        const auto* store = get_store<T>(false);
        return is_alive(e) && store && store->has(e.index());
    }

    template <typename T>
    T& get_component(Entity e) {
        NEON_ASSERT(is_alive(e), "cannot access a dead entity");
        auto* store = get_store<T>(true);
        NEON_ASSERT(store->has(e.index()), "component is not attached to entity");
        return store->get(e.index());
    }

    template <typename T>
    const T& get_component(Entity e) const {
        NEON_ASSERT(is_alive(e), "cannot access a dead entity");
        const auto* store = get_store<T>(false);
        NEON_ASSERT(store && store->has(e.index()), "component is not attached to entity");
        return store->get(e.index());
    }

    template <typename T>
    void remove_component(Entity e) {
        if (!is_alive(e)) return;
        auto* store = get_store<T>(false);
        if (store) store->remove(e.index());
    }

    template <typename T>
    usize count() const {
        const auto* store = get_store<T>(false);
        return store ? store->count() : 0;
    }

    // Invoke f(entity, component&) for every entity with component T.
    template <typename T, typename F>
    void view(F&& f) {
        auto* store = get_store<T>(false);
        if (!store) return;
        const auto& dense = store->dense();
        auto& comps = store->values();
        for (size_t i = 0; i < dense.size(); ++i) {
            const u32 index = dense[i];
            f(Entity{index, generations_[index]}, comps[i]);
        }
    }

    // Invoke f(entity, first&, second&) for entities having both components.
    template <typename T0, typename T1, typename F>
    void view(F&& f) {
        auto* first = get_store<T0>(false);
        auto* second = get_store<T1>(false);
        if (!first || !second) return;
        if (first->count() <= second->count()) {
            const auto& dense = first->dense();
            auto& first_values = first->values();
            for (size_t i = 0; i < dense.size(); ++i) {
                const u32 index = dense[i];
                if (!second->has(index)) continue;
                f(Entity{index, generations_[index]}, first_values[i], second->get(index));
            }
        } else {
            const auto& dense = second->dense();
            auto& second_values = second->values();
            for (size_t i = 0; i < dense.size(); ++i) {
                const u32 index = dense[i];
                if (!first->has(index)) continue;
                f(Entity{index, generations_[index]}, first->get(index), second_values[i]);
            }
        }
    }

    // Systems run in insertion order.
    void add_system(std::unique_ptr<System> sys) { systems_.push_back(std::move(sys)); }
    void update(f32 dt);

    usize living_entity_count() const { return alive_count_; }

private:
    template <typename T>
    ComponentStore<T>* get_store(bool create) {
        const ComponentId id = component_id<T>();
        if (id < stores_.size() && stores_[id])
            return static_cast<ComponentStore<T>*>(stores_[id].get());
        if (!create) return nullptr;
        if (id >= stores_.size()) stores_.resize(static_cast<usize>(id) + 1);
        auto store = std::make_unique<ComponentStore<T>>();
        ComponentStore<T>* ptr = store.get();
        stores_[id] = std::move(store);
        return ptr;
    }

    template <typename T>
    const ComponentStore<T>* get_store(bool /*create*/) const {
        const ComponentId id = component_id<T>();
        if (id >= stores_.size() || !stores_[id]) return nullptr;
        return static_cast<const ComponentStore<T>*>(stores_[id].get());
    }

    std::vector<u32> generations_; // entity index -> current generation
    std::vector<u8> alive_;        // entity index -> live flag
    std::vector<u32> free_indices_;
    u32 alive_count_ = 0;

    std::vector<std::unique_ptr<IComponentStore>> stores_;
    std::vector<std::unique_ptr<System>> systems_;
};

} // namespace ecs
} // namespace neon
