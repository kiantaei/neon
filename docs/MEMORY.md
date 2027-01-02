# Memory Allocators & Free-Buffer Recycling
Neon has a full native memory system so your game stays smooth on **bad systems** (old 4–8 GB laptops, integrated GPUs) and also flies on **powerful systems**. Instead of asking the OS for memory on every allocation, freed blocks are **recycled instantly** through free lists — no malloc/free churn, no page-fault hitches, no fragmentation spikes.
All of this is native C++ in `engine/memory/`. Nothing here needs the editor, and everything ships in the native export.
## The lineup — which allocator when?
| Allocator | Best for | How it works |
|---|---|---|
| **SegregatedPoolAllocator** | Most game objects: entities, components, particles, projectiles | One fixed-block pool per size class (16 B … 256 KiB). Allocation is a single O(1) free-list pop, freed blocks recycle instantly. Pools grow in slabs sized by the hardware tuning. |
| **FreeListAllocator** | Irregular sizes: strings, meshes, variable-length data | One arena carved into variable blocks. Best-fit allocation with splitting, and freeing **coalesces** with neighbors so fragmentation stays low forever. Grows new chunks instead of failing. |
| **LinearAllocator** | Per-frame / per-level temporary data | Bump-pointer allocation (the fastest there is). When a chunk fills it chains a fresh one; oversized requests fall back to the system allocator. `reset()` frees everything at once. |
| **StackAllocator** | Scoped temporaries with mark/pop | Bump allocation with `mark()` / `pop(marker)` — perfect for nested scopes that release in LIFO order. |
| **PoolAllocator** | One exact block size, known up front | Classic fixed-block pool with double-free protection. |
| **SystemAllocator** | Everything else, and the fallback of last resort | OS allocation plus a **recycling cache**: freed blocks are kept in per-size-class free lists and reused instantly; only blocks beyond the cache budget return to the OS. |
## Size classes & the free-buffer cache
Small and medium requests are rounded up to power-of-two size classes (16, 32, 64, 128 … up to 256 KiB). The `SystemAllocator` keeps a free list per class, so `free` followed by `allocate` of a similar size is a cache hit — no OS call at all. Requests larger than 256 KiB, or needing alignment stronger than 16 bytes, bypass the cache and go straight to the OS (they are still tracked and balanced).
The cache budget adapts to the machine (see below): freed memory is returned to the OS promptly on weak machines, and kept for reuse aggressively on powerful ones.
## Hardware auto-tuning (bad PC ↔ powerful PC)
On first use the engine reads total RAM and logical cores once and picks a profile:
| Profile | Machines | Cache budget | Pool growth | Arena chunk |
|---|---|---|---|---|
| **LowRam** | < 6 GB RAM (old laptops) | 2 MiB | 64 blocks | 16 KiB |
| **Balanced** | typical 8–16 GB laptops | 4–16 MiB | 256 blocks | 64 KiB |
| **HighPerformance** | ≥ 16 GB RAM or ≥ 12 cores | 64 MiB | 1024 blocks | 256 KiB |
Weak machines grow gently and hand memory back quickly; powerful machines get big slabs and deep caches so the allocator almost never touches the OS in the hot loop. You can pin your own profile from code or settings:
```cpp
#include "memory/allocator.h"
using namespace neon::memory;
MemoryTuning t;
t.profile = MemoryProfile::LowRam;      // or Balanced / HighPerformance
t.system_cache_max_bytes = 2 * 1024 * 1024;
set_memory_tuning_override(t);
// ... later:
clear_memory_tuning_override();         // back to auto-detection
```
## Quick C++ usage
```cpp
#include "memory/allocator.h"
#include "memory/segregated_pool_allocator.h"
#include "memory/free_list_allocator.h"
#include "memory/linear_allocator.h"
using namespace neon::memory;
// General-purpose: segregated pools (O(1), zero fragmentation)
SegregatedPoolAllocator pool;
void* entity = pool.allocate(sizeof(MyEntity));
pool.deallocate(entity, sizeof(MyEntity)); // recycled instantly
// Variable sizes: coalescing free-list arena
FreeListAllocator arena;
void* mesh = arena.allocate(mesh_bytes);
arena.deallocate(mesh);
// Per-frame scratch: linear arena, reset every frame
LinearAllocator frame(1024 * 1024);
void* tmp = frame.allocate(4096);
// ... use tmp ...
frame.reset(); // everything released at once, no per-object frees
// Stats (lock-free, safe from any thread):
auto snap = global_memory_stats().snapshot();
// snap.cache_hits, snap.cache_misses, snap.cache_evictions,
// snap.fallback_allocations, snap.current_bytes, snap.peak_bytes ...
```
## Stats & the doctor command
`global_memory_stats()` reports lock-free counters: total allocated/freed bytes, current and peak usage, live allocation count, plus the recycling counters (`cache_hits`, `cache_misses`, `cache_evictions`, `fallback_allocations`). The CLI `doctor` command prints the tracked allocator bytes from the same snapshot. A healthy game shows cache hits dominating misses — if misses climb, grow the profile or move hot objects onto the segregated pools.
## Behavior change worth knowing
The `LinearAllocator` used to fail (`nullptr`) when its single fixed arena filled up. It now **grows a new chunk** and keeps serving small requests; only requests larger than the tuned chunk size go to the system fallback. Existing code that relied on `nullptr` as an "arena full" signal should check `chunk_count()` / `fallback_blocks()` instead, or call `reset()` per phase as intended.
## Performance tips
- Put per-frame churn (particles, temp vectors, pathfinding scratch) on the **LinearAllocator** and `reset()` each frame — zero free cost.
- Put long-lived game objects of mixed sizes on the **SegregatedPoolAllocator** — O(1) both ways, no fragmentation ever.
- Use the **FreeListAllocator** when sizes are truly irregular and long-lived; coalescing keeps the arena from slowly rotting into Swiss cheese.
- On weak machines, prefer `LowRam` tuning (auto-detected under 6 GB): smaller caches mean memory returns to the OS fast, which helps 4 GB laptops stay out of the swap file.
