#include "ecs/world.h"

namespace neon {
namespace ecs {

World::World() = default;
World::~World() = default;

Entity World::create_entity() {
    u32 index = 0;
    u32 generation = 1;

    if (!free_indices_.empty()) {
        index = free_indices_.back();
        free_indices_.pop_back();
        generation = generations_[index] + 1;
        // Zero is reserved for the null entity; skip it after wraparound.
        if (generation == 0) generation = 1;
        generations_[index] = generation;
        alive_[index] = 1;
    } else {
        index = static_cast<u32>(generations_.size());
        generations_.push_back(1);
        alive_.push_back(1);
    }

    ++alive_count_;
    return Entity{index, generation};
}

void World::destroy_entity(Entity e) {
    if (!is_alive(e)) return;

    const u32 index = e.index();
    for (auto& store : stores_) {
        if (store) store->remove(index);
    }

    alive_[index] = 0;
    --alive_count_;
    free_indices_.push_back(index);
}

bool World::is_alive(Entity e) const {
    if (!e.valid()) return false;
    const u32 index = e.index();
    return index < alive_.size() && alive_[index] != 0 &&
           generations_[index] == e.generation();
}

std::vector<Entity> World::entities() const {
    std::vector<Entity> result;
    result.reserve(alive_count_);
    for (u32 index = 0; index < generations_.size(); ++index) {
        if (alive_[index] != 0) result.push_back(Entity{index, generations_[index]});
    }
    return result;
}

void World::clear() {
    for (u32 index = 0; index < alive_.size(); ++index) alive_[index] = 0;
    alive_count_ = 0;
    free_indices_.clear();
    free_indices_.reserve(alive_.size());
    for (u32 index = 0; index < alive_.size(); ++index) free_indices_.push_back(index);
    stores_.clear();
}

void World::update(f32 dt) {
    // Systems are expected not to add/remove systems during update. This keeps
    // iteration stable and makes system ordering deterministic.
    for (auto& system : systems_) system->update(*this, dt);
}

} // namespace ecs
} // namespace neon
