#include "neon_game.h"

// Press F5 in the NEON IDE to build and play your changes.
extern "C" void neon_tick(NeonFrame* player)
{
    const float walk_speed = 6.0f;
    const float boost = 1.5f;
    player->speed = player->pickups >= 3 ? walk_speed * boost : walk_speed;
    player->jump = 8.2f;
    player->gravity = 22.0f;
    player->pickup_radius = 0.75f;
    player->points_per_pickup = pickup_value(player->pickups);
}
