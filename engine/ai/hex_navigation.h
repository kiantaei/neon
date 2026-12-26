#pragma once

#include "core/types.h"
#include <functional>
#include <vector>

namespace neon::ai {

struct HexCell {
    i32 col = 0, row = 0;
    bool operator==(const HexCell&) const = default;
};

enum class HexLayout { odd_rows, even_rows, odd_columns, even_columns };

struct HexGridNav {
    i32 cols = 0, rows = 0;
    HexLayout layout = HexLayout::odd_rows;
    std::function<bool(i32, i32)> blocked;
    std::function<i32(i32, i32)> cost;
    bool in_bounds(HexCell cell) const;
    std::vector<HexCell> neighbors(HexCell cell) const;
};

struct HexReach {
    HexCell cell;
    i64 cost;
};

// Costs are charged on entry, defaulting to 10 and clamped to at least one.
std::vector<HexCell> find_path(const HexGridNav& grid, HexCell start, HexCell goal);
std::vector<HexReach> reachable_cells(const HexGridNav& grid, HexCell start, i64 budget);

} // namespace neon::ai
