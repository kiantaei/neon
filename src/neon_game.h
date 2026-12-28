#pragma once

// NEON supplies these values for every tick. Change only the gameplay outputs.
typedef struct NeonFrame {
    float x, y, z, elapsed;
    float forward, strafe;
    int grounded, jump_pressed, pickups;

    // Gameplay outputs
    float speed, jump, gravity, pickup_radius;
    int points_per_pickup;
} NeonFrame;

#ifdef __cplusplus
extern "C" {
#endif

int pickup_value(int collected);
void neon_tick(NeonFrame* player);

#ifdef __cplusplus
}
#endif
