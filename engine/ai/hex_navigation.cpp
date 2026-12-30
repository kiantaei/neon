#include "ai/hex_navigation.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <queue>
#include <tuple>

namespace neon::ai {
namespace {
constexpr usize kMaxScratchCells = 262144;

usize gather_neighbors(const HexGridNav& grid, HexCell cell, std::array<HexCell, 6>& out) {
    if (!grid.in_bounds(cell)) return 0;
    const bool columns = grid.layout == HexLayout::odd_columns || grid.layout == HexLayout::even_columns;
    const bool even = grid.layout == HexLayout::even_columns || grid.layout == HexLayout::even_rows;
    const int shift = (((columns ? cell.col : cell.row) & 1) != 0) != even ? 1 : -1;
    const HexCell directions[] = {{-1,0}, {1,0}, {0,-1}, {0,1}, {shift,-1}, {shift,1}};
    usize count = 0;
    for (auto delta : directions) {
        if (columns) std::swap(delta.col, delta.row);
        const HexCell next{cell.col + delta.col, cell.row + delta.row};
        if (grid.in_bounds(next)) out[count++] = next;
    }
    return count;
}

struct HexScratch {
    struct Item {
        i64 dist;
        i32 row;
        i32 col;
        bool operator>(const Item& o) const { return dist > o.dist; }
    };
    u32 generation = 0;
    std::vector<i64> costs;
    std::vector<u32> stamp;
    std::vector<HexCell> parents;
    std::vector<Item> heap;

    u32 begin(usize size) {
        if (costs.size() < size) {
            costs.resize(size);
            stamp.resize(size, 0);
            parents.resize(size);
        }
        if (++generation == 0) {
            std::fill(stamp.begin(), stamp.end(), 0u);
            generation = 1;
        }
        heap.clear();
        return generation;
    }

    void trim_if_oversized() {
        if (costs.size() > kMaxScratchCells) {
            std::vector<i64>().swap(costs);
            std::vector<u32>().swap(stamp);
            std::vector<HexCell>().swap(parents);
            std::vector<Item>().swap(heap);
        }
    }
};

thread_local HexScratch g_hex_scratch;
} // namespace

bool HexGridNav::in_bounds(HexCell cell) const {
    return cell.col >= 0 && cell.row >= 0 && cell.col < cols && cell.row < rows;
}

std::vector<HexCell> HexGridNav::neighbors(HexCell cell) const {
    std::array<HexCell, 6> buf{};
    const usize count = gather_neighbors(*this, cell, buf);
    std::vector<HexCell> result;
    result.reserve(count);
    for (usize i = 0; i < count; ++i) result.push_back(buf[i]);
    return result;
}

namespace {
bool open(const HexGridNav& grid, HexCell cell) {
    return grid.in_bounds(cell) && (!grid.blocked || !grid.blocked(cell.col, cell.row));
}

std::vector<HexReach> search(const HexGridNav& grid, HexCell start, HexCell goal, i64 budget) {
    if (budget < 0 || !open(grid, start)) return {};
    const usize cols = static_cast<usize>(grid.cols);
    const auto index = [cols](HexCell cell) { return static_cast<usize>(cell.row) * cols + static_cast<usize>(cell.col); };
    const usize size = static_cast<usize>(grid.cols) * grid.rows;
    struct TrimGuard {
        ~TrimGuard() { g_hex_scratch.trim_if_oversized(); }
    } trim;
    const u32 gen = g_hex_scratch.begin(size);
    auto& costs = g_hex_scratch.costs;
    auto& stamp = g_hex_scratch.stamp;
    auto& parents = g_hex_scratch.parents;
    auto& heap = g_hex_scratch.heap;
    const auto greater = [](const HexScratch::Item& a, const HexScratch::Item& b) { return a.dist > b.dist; };

    const usize start_idx = index(start);
    stamp[start_idx] = gen;
    costs[start_idx] = 0;
    heap.push_back({0, start.row, start.col});
    std::vector<HexReach> result;
    std::array<HexCell, 6> nb{};
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), greater);
        const HexScratch::Item top = heap.back();
        heap.pop_back();
        const i64 distance = top.dist;
        const i32 row = top.row;
        const i32 col = top.col;
        HexCell cell{col, row};
        const usize cidx = index(cell);
        if (stamp[cidx] != gen || distance != costs[cidx]) continue;
        if (cell == goal) {
            while (cell != start) {
                const usize idx = index(cell);
                result.push_back({cell, costs[idx]});
                cell = parents[idx];
            }
            result.push_back({start, 0});
            std::reverse(result.begin(), result.end());
            return result;
        }
        if (goal.col < 0) result.push_back({cell, distance});
        const usize nb_count = gather_neighbors(grid, cell, nb);
        for (usize i = 0; i < nb_count; ++i) {
            const HexCell next = nb[i];
            if (!open(grid, next)) continue;
            const i32 step = grid.cost ? std::max(1, grid.cost(next.col, next.row)) : 10;
            if (step > budget - distance) continue;
            const i64 next_cost = distance + step;
            const usize nidx = index(next);
            const i64 old_cost = (stamp[nidx] == gen) ? costs[nidx] : INT64_MAX;
            if (next_cost >= old_cost) continue;
            stamp[nidx] = gen;
            costs[nidx] = next_cost;
            parents[nidx] = cell;
            heap.push_back({next_cost, next.row, next.col});
            std::push_heap(heap.begin(), heap.end(), greater);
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
