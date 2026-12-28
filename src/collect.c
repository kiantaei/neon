#include "neon_game.h"

int pickup_value(int collected)
{
    return collected >= 3 ? 20 : 10;
}
