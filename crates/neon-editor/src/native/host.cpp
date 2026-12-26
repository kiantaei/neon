#include "neon_game.h"
#include <iostream>
#include <limits>
#include <locale>

// Keep user code outside the editor process. Each input line describes one
// NEON simulation tick, and each response contains the gameplay settings.
int main()
{
    std::cin.imbue(std::locale::classic());
    std::cout.imbue(std::locale::classic());
    std::cout.precision(std::numeric_limits<float>::max_digits10);
    NeonFrame frame{};
    while (std::cin >> frame.x >> frame.y >> frame.z >> frame.elapsed
                    >> frame.forward >> frame.strafe >> frame.grounded
                    >> frame.jump_pressed >> frame.pickups >> frame.speed
                    >> frame.jump >> frame.gravity >> frame.pickup_radius) {
        frame.points_per_pickup = 10;
        neon_tick(&frame);
        std::cout << "NEON " << frame.speed << ' ' << frame.jump << ' '
                  << frame.gravity << ' ' << frame.pickup_radius << ' '
                  << frame.points_per_pickup << std::endl;
    }
    return 0;
}
