#include "ai/hex_navigation.h"
#include <algorithm>
#include <queue>
#include <tuple>

namespace neon::ai {

bool HexGridNav::in_bounds(HexCell cell) const {
    return cell.col >= 0 && cell.row >= 0 && cell.col < cols && cell.row < rows;
}

std::vector<HexCell> HexGridNav::neighbors(HexCell cell) const {
    std::vector<HexCell> result;
    if (!in_bounds(cell)) return result;
    const bool columns = layout == HexLayout::odd_columns || layout == HexLayout::even_columns;
    const bool even = layout == HexLayout::even_columns || layout == HexLayout::even_rows;
    const int shift = (((columns ? cell.col : cell.row) & 1) != 0) != even ? 1 : -1;
    const HexCell directions[] = {{-1,0}, {1,0}, {0,-1}, {0,1}, {shift,-1}, {shift,1}};
    result.reserve(6);
    for (auto delta : directions) {
        if (columns) std::swap(delta.col, delta.row);
        const HexCell next{cell.col + delta.col, cell.row + delta.row};
        if (in_bounds(next)) result.push_back(next);
    }
    return result;
}

namespace {
bool open(const HexGridNav& grid, HexCell cell) {
    return grid.in_bounds(cell) && (!grid.blocked || !grid.blocked(cell.col, cell.row));
}

std::vector<HexReach> search(const HexGridNav& grid, HexCell start, HexCell goal, i64 budget) {
    if (budget < 0 || !open(grid, start)) return {};
    const auto index = [&](HexCell cell) { return static_cast<usize>(cell.row) * grid.cols + cell.col; };
    const usize size = static_cast<usize>(grid.cols) * grid.rows;
    std::vector<i64> costs(size, INT64_MAX);
    std::vector<HexCell> parents(size);
    using Item = std::tuple<i64, i32, i32>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    queue.emplace(0, start.row, start.col);
    costs[index(start)] = 0;
    std::vector<HexReach> result;
    while (!queue.empty()) {
        const auto [distance, row, col] = queue.top();
        queue.pop();
        HexCell cell{col, row};
        if (distance != costs[index(cell)]) continue;
        if (cell == goal) {
            while (cell != start) {
                result.push_back({cell, costs[index(cell)]});
                cell = parents[index(cell)];
            }
            result.push_back({start, 0});
            std::reverse(result.begin(), result.end());
            return result;
        }
        if (goal.col < 0) result.push_back({cell, distance});
        for (auto next : grid.neighbors(cell)) {
            if (!open(grid, next)) continue;
            const i32 step = grid.cost ? std::max(1, grid.cost(next.col, next.row)) : 10;
            if (step > budget - distance || distance + step >= costs[index(next)]) continue;
            costs[index(next)] = distance + step;
            parents[index(next)] = cell;
            queue.emplace(distance + step, next.row, next.col);
        }
    }
    return result;
}
} // namespace

std::vector<HexCell> find_path(const HexGridNav& grid, HexCell start, HexCell goal) {
    std::vector<HexCell> path;
    if (open(grid, goal))
        for (const auto& entry : search(grid, start, goal, INT64_MAX)) path.push_back(entry.cell);
    return path;
}

std::vector<HexReach> reachable_cells(const HexGridNav& grid, HexCell start, i64 budget) {
    return search(grid, start, {-1, -1}, budget);
}

} // namespace neon::ai
