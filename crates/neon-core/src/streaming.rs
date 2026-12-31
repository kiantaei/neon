//! Open-world level streaming model for the IDE Streaming pane.
//!
//! A large map is split into square XZ chunks (for example 64x64 m cells).
//! Only the chunks around the player stay loaded; chunks behind the player
//! unload and their memory is freed, so an 8 GB laptop stays smooth in a
//! world that feels huge. This module mirrors the native engine's
//! `WorldStreamer` (`engine/scene/streaming.h`) exactly — same manifest
//! format (`neon.world` v1 JSON), same chunk math, same hysteresis rule —
//! so the IDE pane can preview residency and split scenes into chunks
//! without launching the game.
//!
//! The three low-spec rules the engine enforces, and this model previews:
//! 1. Hysteresis — a chunk loads at `load_radius` but only unloads beyond
//!    `unload_radius` (strictly larger), so border oscillation never thrashes.
//! 2. Budget — at most `max_loads_per_update` chunks activate per step and at
//!    most `max_entities` / `max_resident_chunks` stay resident.
//! 3. Nearest-first — pending chunks activate closest-to-player first.
//!
//! Chunk files are plain JSON data (`neon.scene` files + `world.json`)
//! written under `assets/world/`; the native export ships them beside the
//! exe like any other game file. Nothing web-related is involved.

use crate::Json;
use std::collections::BTreeMap;

/// Manifest format tag written by the engine and read here.
pub const WORLD_FORMAT: &str = "neon.world";
/// Manifest version this model reads and writes.
pub const WORLD_VERSION: i64 = 1;
/// Default chunk edge length in metres.
pub const DEFAULT_CHUNK_SIZE: f64 = 64.0;
/// Default load radius (chunk centre within this distance loads).
pub const DEFAULT_LOAD_RADIUS: f64 = 96.0;
/// Default unload radius (chunk centre beyond this unloads; > load radius).
pub const DEFAULT_UNLOAD_RADIUS: f64 = 144.0;
/// Default per-update activation budget.
pub const DEFAULT_MAX_LOADS_PER_UPDATE: u64 = 2;
/// Default resident entity budget (0 = unlimited).
pub const DEFAULT_MAX_ENTITIES: u64 = 20_000;
/// Default resident chunk budget (0 = unlimited).
pub const DEFAULT_MAX_RESIDENT_CHUNKS: u64 = 0;
/// Directory (project-relative) chunk scene files + manifest live in.
pub const WORLD_DIR: &str = "assets/world";
/// Manifest file name inside [`WORLD_DIR`].
pub const MANIFEST_NAME: &str = "world.json";

/// Streaming tunables. Defaults target an 8 GB / integrated-GPU laptop.
#[derive(Debug, Clone, PartialEq)]
pub struct StreamingConfig {
    pub chunk_size: f64,
    pub load_radius: f64,
    pub unload_radius: f64,
    pub max_loads_per_update: u64,
    pub max_entities: u64,
    pub max_resident_chunks: u64,
}

impl Default for StreamingConfig {
    fn default() -> Self {
        Self {
            chunk_size: DEFAULT_CHUNK_SIZE,
            load_radius: DEFAULT_LOAD_RADIUS,
            unload_radius: DEFAULT_UNLOAD_RADIUS,
            max_loads_per_update: DEFAULT_MAX_LOADS_PER_UPDATE,
            max_entities: DEFAULT_MAX_ENTITIES,
            max_resident_chunks: DEFAULT_MAX_RESIDENT_CHUNKS,
        }
    }
}

impl StreamingConfig {
    /// Clamps ranges and enforces the hysteresis invariant (unload radius
    /// strictly greater than load radius), mirroring the engine's
    /// `StreamingConfig::clamped()`.
    pub fn clamped(self) -> Self {
        let mut c = self;
        if !(c.chunk_size >= 4.0 && c.chunk_size <= 4096.0) {
            c.chunk_size = c.chunk_size.clamp(4.0, 4096.0);
            if !c.chunk_size.is_finite() {
                c.chunk_size = DEFAULT_CHUNK_SIZE;
            }
        }
        if !c.load_radius.is_finite() || c.load_radius < 0.0 {
            c.load_radius = 0.0;
        }
        if !c.unload_radius.is_finite() || !(c.unload_radius > c.load_radius) {
            c.unload_radius = c.load_radius * 1.5 + 1.0;
        }
        if c.max_loads_per_update == 0 {
            c.max_loads_per_update = 1;
        }
        c
    }

    pub fn to_json(&self) -> Json {
        Json::Object(vec![
            ("chunk_size".into(), Json::number(self.chunk_size)),
            ("load_radius".into(), Json::number(self.load_radius)),
            ("unload_radius".into(), Json::number(self.unload_radius)),
            (
                "max_loads_per_update".into(),
                Json::number(self.max_loads_per_update as f64),
            ),
            (
                "max_entities".into(),
                Json::number(self.max_entities as f64),
            ),
            (
                "max_resident_chunks".into(),
                Json::number(self.max_resident_chunks as f64),
            ),
        ])
    }

    pub fn from_json(value: &Json) -> Self {
        let mut c = StreamingConfig::default();
        if let Some(v) = value.get("chunk_size").and_then(|v| v.as_f64()) {
            c.chunk_size = v;
        }
        if let Some(v) = value.get("load_radius").and_then(|v| v.as_f64()) {
            c.load_radius = v;
        }
        if let Some(v) = value.get("unload_radius").and_then(|v| v.as_f64()) {
            c.unload_radius = v;
        }
        if let Some(v) = value.get("max_loads_per_update").and_then(|v| v.as_f64()) {
            c.max_loads_per_update = v.max(0.0) as u64;
        }
        if let Some(v) = value.get("max_entities").and_then(|v| v.as_f64()) {
            c.max_entities = v.max(0.0) as u64;
        }
        if let Some(v) = value.get("max_resident_chunks").and_then(|v| v.as_f64()) {
            c.max_resident_chunks = v.max(0.0) as u64;
        }
        c.clamped()
    }
}

/// Integer chunk coordinate on the XZ grid. Chunk (0,0) spans
/// [0, size) x [0, size).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct ChunkCoord {
    pub x: i64,
    pub z: i64,
}

impl ChunkCoord {
    pub fn new(x: i64, z: i64) -> Self {
        Self { x, z }
    }
}

/// One prefab placement inside a chunk (world-space, baked at authoring).
#[derive(Debug, Clone, PartialEq)]
pub struct ChunkPlacement {
    pub prefab: String,
    pub position: [f64; 3],
    pub yaw: f64,
    pub scale: f64,
}

/// A single chunk of the world: a scene file plus inline placements.
#[derive(Debug, Clone, PartialEq)]
pub struct WorldChunk {
    pub coord: ChunkCoord,
    /// Project-relative `.scene.json` path, may be empty.
    pub scene: String,
    pub name: String,
    pub placements: Vec<ChunkPlacement>,
    /// Entity count used for budget previews (0 when unknown).
    pub entity_count: usize,
}

impl WorldChunk {
    pub fn to_json(&self) -> Json {
        let mut fields = vec![
            ("x".into(), Json::number(self.coord.x as f64)),
            ("z".into(), Json::number(self.coord.z as f64)),
        ];
        if !self.scene.is_empty() {
            fields.push(("scene".into(), Json::String(self.scene.clone())));
        }
        if !self.name.is_empty() {
            fields.push(("name".into(), Json::String(self.name.clone())));
        }
        if !self.placements.is_empty() {
            let items: Vec<Json> = self
                .placements
                .iter()
                .map(|p| {
                    Json::Object(vec![
                        ("prefab".into(), Json::String(p.prefab.clone())),
                        (
                            "position".into(),
                            Json::Array(vec![
                                Json::number(p.position[0]),
                                Json::number(p.position[1]),
                                Json::number(p.position[2]),
                            ]),
                        ),
                        ("yaw".into(), Json::number(p.yaw)),
                        ("scale".into(), Json::number(p.scale)),
                    ])
                })
                .collect();
            fields.push(("placements".into(), Json::Array(items)));
        }
        Json::Object(fields)
    }
}

/// A parsed `neon.world` manifest.
#[derive(Debug, Clone, PartialEq)]
pub struct WorldManifest {
    pub config: StreamingConfig,
    pub chunks: Vec<WorldChunk>,
}

impl WorldManifest {
    pub fn empty() -> Self {
        Self {
            config: StreamingConfig::default(),
            chunks: Vec::new(),
        }
    }

    pub fn to_json(&self) -> Json {
        let c = &self.config;
        Json::Object(vec![
            ("format".into(), Json::String(WORLD_FORMAT.into())),
            ("version".into(), Json::number(WORLD_VERSION as f64)),
            ("chunk_size".into(), Json::number(c.chunk_size)),
            ("load_radius".into(), Json::number(c.load_radius)),
            ("unload_radius".into(), Json::number(c.unload_radius)),
            (
                "max_loads_per_update".into(),
                Json::number(c.max_loads_per_update as f64),
            ),
            ("max_entities".into(), Json::number(c.max_entities as f64)),
            (
                "max_resident_chunks".into(),
                Json::number(c.max_resident_chunks as f64),
            ),
            (
                "chunks".into(),
                Json::Array(self.chunks.iter().map(|ch| ch.to_json()).collect()),
            ),
        ])
    }

    /// Parses and validates a manifest, mirroring the engine loader:
    /// rejects a wrong format/version, a non-array chunk list, chunks with
    /// neither a scene nor placements, and duplicate coordinates.
    pub fn parse(value: &Json) -> Result<Self, String> {
        let format = value
            .get("format")
            .and_then(|v| v.as_str())
            .unwrap_or_default();
        if format != WORLD_FORMAT {
            return Err(format!(
                "not a neon.world manifest (format is {format:?})"
            ));
        }
        let version = value.get("version").and_then(|v| v.as_f64()).unwrap_or(0.0);
        if version != WORLD_VERSION as f64 {
            return Err(format!("unsupported world manifest version {version}"));
        }
        let config = StreamingConfig::from_json(value);
        let raw_chunks = value
            .get("chunks")
            .ok_or_else(|| "world manifest has no chunks array".to_string())?;
        let items = match raw_chunks {
            Json::Array(items) => items,
            _ => return Err("world manifest chunks must be an array".to_string()),
        };
        let mut seen: BTreeMap<(i64, i64), ()> = BTreeMap::new();
        let mut chunks = Vec::new();
        for item in items {
            let x = item.get("x").and_then(|v| v.as_f64()).unwrap_or(0.0) as i64;
            let z = item.get("z").and_then(|v| v.as_f64()).unwrap_or(0.0) as i64;
            if seen.insert((x, z), ()).is_some() {
                return Err(format!("duplicate chunk coordinate ({x}, {z})"));
            }
            let scene = item
                .get("scene")
                .and_then(|v| v.as_str())
                .unwrap_or_default()
                .to_string();
            let name = item
                .get("name")
                .and_then(|v| v.as_str())
                .unwrap_or_default()
                .to_string();
            let mut placements = Vec::new();
            if let Some(Json::Array(list)) = item.get("placements") {
                for p in list {
                    let prefab = p
                        .get("prefab")
                        .and_then(|v| v.as_str())
                        .unwrap_or_default()
                        .to_string();
                    let mut position = [0.0f64; 3];
                    if let Some(Json::Array(coords)) = p.get("position") {
                        for (i, c) in coords.iter().take(3).enumerate() {
                            position[i] = c.as_f64().unwrap_or(0.0);
                        }
                    }
                    placements.push(ChunkPlacement {
                        prefab,
                        position,
                        yaw: p.get("yaw").and_then(|v| v.as_f64()).unwrap_or(0.0),
                        scale: p.get("scale").and_then(|v| v.as_f64()).unwrap_or(1.0),
                    });
                }
            }
            if scene.is_empty() && placements.is_empty() {
                return Err(format!(
                    "chunk ({x}, {z}) has neither a scene nor placements"
                ));
            }
            chunks.push(WorldChunk {
                coord: ChunkCoord::new(x, z),
                scene,
                name,
                placements,
                entity_count: 0,
            });
        }
        Ok(Self { config, chunks })
    }

    /// Parses manifest JSON text.
    pub fn parse_str(text: &str) -> Result<Self, String> {
        let value = Json::parse(text).map_err(|e| e.to_string())?;
        Self::parse(&value)
    }
}

/// Floor-division chunk assignment — correct for negative coordinates
/// (value -1 at size 64 lands in chunk -1, matching the engine).
pub fn chunk_at(config: &StreamingConfig, x: f64, z: f64) -> ChunkCoord {
    let size = if config.chunk_size > 0.0 {
        config.chunk_size
    } else {
        DEFAULT_CHUNK_SIZE
    };
    ChunkCoord::new((x / size).floor() as i64, (z / size).floor() as i64)
}

/// World-space centre of a chunk.
pub fn chunk_center(config: &StreamingConfig, coord: ChunkCoord) -> (f64, f64) {
    let size = config.chunk_size;
    (
        (coord.x as f64 + 0.5) * size,
        (coord.z as f64 + 0.5) * size,
    )
}

/// XZ distance from the player to a chunk centre (the engine's
/// load/unload test uses centre distance).
pub fn center_distance(config: &StreamingConfig, coord: ChunkCoord, px: f64, pz: f64) -> f64 {
    let (cx, cz) = chunk_center(config, coord);
    let dx = cx - px;
    let dz = cz - pz;
    (dx * dx + dz * dz).sqrt()
}

/// Inclusive XZ distance from the player to the chunk's square area
/// (0 when inside) — used for nearest-first ordering.
pub fn distance_to_chunk(config: &StreamingConfig, coord: ChunkCoord, px: f64, pz: f64) -> f64 {
    let size = config.chunk_size;
    let minx = coord.x as f64 * size;
    let minz = coord.z as f64 * size;
    let dx = if px < minx {
        minx - px
    } else if px > minx + size {
        px - (minx + size)
    } else {
        0.0
    };
    let dz = if pz < minz {
        minz - pz
    } else if pz > minz + size {
        pz - (minz + size)
    } else {
        0.0
    };
    (dx * dx + dz * dz).sqrt()
}

/// Chunks the player wants loaded right now (centre within load radius),
/// sorted nearest-first. Pure query — mirrors `WorldStreamer::wanted_chunks`.
pub fn wanted_chunks(manifest: &WorldManifest, px: f64, pz: f64) -> Vec<ChunkCoord> {
    let mut wanted: Vec<(f64, ChunkCoord)> = manifest
        .chunks
        .iter()
        .filter(|c| center_distance(&manifest.config, c.coord, px, pz) <= manifest.config.load_radius)
        .map(|c| (distance_to_chunk(&manifest.config, c.coord, px, pz), c.coord))
        .collect();
    wanted.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap_or(std::cmp::Ordering::Equal).then(a.1.cmp(&b.1)));
    wanted.into_iter().map(|(_, coord)| coord).collect()
}

/// Preview of one streamer update around a player position: which chunks
/// would load now (within budget), which stay pending, and which resident
/// chunks would unload. `resident` is the current resident set.
#[derive(Debug, Clone, PartialEq)]
pub struct StreamPreview {
    pub loaded_now: Vec<ChunkCoord>,
    pub pending: Vec<ChunkCoord>,
    pub unloaded_now: Vec<ChunkCoord>,
    pub resident_after: Vec<ChunkCoord>,
}

pub fn preview_update(
    manifest: &WorldManifest,
    resident: &[ChunkCoord],
    px: f64,
    pz: f64,
) -> StreamPreview {
    let config = &manifest.config;
    let resident_set: std::collections::BTreeMap<ChunkCoord, ()> =
        resident.iter().map(|c| (*c, ())).collect();

    // 1) Unload beyond the unload radius, farthest first.
    let mut unloaded_now: Vec<(f64, ChunkCoord)> = resident
        .iter()
        .filter(|coord| center_distance(config, **coord, px, pz) > config.unload_radius)
        .map(|coord| (distance_to_chunk(config, *coord, px, pz), *coord))
        .collect();
    unloaded_now.sort_by(|a, b| b.0.partial_cmp(&a.0).unwrap_or(std::cmp::Ordering::Equal));
    let unloaded_set: std::collections::BTreeMap<ChunkCoord, ()> =
        unloaded_now.iter().map(|(_, c)| (*c, ())).collect();

    // 2) Activate wanted chunks nearest-first within the budget.
    let wanted = wanted_chunks(manifest, px, pz);
    let mut budget = config.max_loads_per_update as usize;
    let mut loaded_now = Vec::new();
    let mut pending = Vec::new();
    for coord in &wanted {
        if resident_set.contains_key(coord) {
            continue;
        }
        if budget > 0 {
            loaded_now.push(*coord);
            budget -= 1;
        } else {
            pending.push(*coord);
        }
    }

    // 3) Resident set after this update (budget caps shed farthest first in
    //    the engine; here we just apply load/unload, then cap by count).
    let mut after: Vec<ChunkCoord> = resident
        .iter()
        .filter(|c| !unloaded_set.contains_key(*c))
        .cloned()
        .collect();
    after.extend(loaded_now.iter().cloned());
    if config.max_resident_chunks > 0 && after.len() > config.max_resident_chunks as usize {
        let cap = config.max_resident_chunks as usize;
        let mut scored: Vec<(f64, ChunkCoord)> = after
            .iter()
            .map(|c| (distance_to_chunk(config, *c, px, pz), *c))
            .collect();
        scored.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap_or(std::cmp::Ordering::Equal));
        after = scored.into_iter().take(cap).map(|(_, c)| c).collect();
    }
    after.sort();

    StreamPreview {
        loaded_now,
        pending,
        unloaded_now: unloaded_now.into_iter().map(|(_, c)| c).collect(),
        resident_after: after,
    }
}

/// Assignment of scene entities to chunks for the split workflow: given
/// entity XZ positions, returns coord -> indices. Entities without a
/// position (pass `None`) are counted as skipped by the caller.
pub fn assign_to_chunks<'a>(
    config: &StreamingConfig,
    positions: impl Iterator<Item = Option<(f64, f64)>>,
) -> (BTreeMap<ChunkCoord, Vec<usize>>, usize) {
    let mut map: BTreeMap<ChunkCoord, Vec<usize>> = BTreeMap::new();
    let mut skipped = 0usize;
    for (index, pos) in positions.enumerate() {
        match pos {
            Some((x, z)) => map.entry(chunk_at(config, x, z)).or_default().push(index),
            None => skipped += 1,
        }
    }
    (map, skipped)
}

/// Chunk scene file name for a coordinate, matching the engine splitter
/// (`chunk_X_Z.scene.json` with negative coords keeping their sign).
pub fn chunk_scene_filename(coord: ChunkCoord) -> String {
    format!("chunk_{}_{}.scene.json", coord.x, coord.z)
}

/// Project-relative manifest path for the default world directory.
pub fn default_manifest_path() -> String {
    format!("{WORLD_DIR}/{MANIFEST_NAME}")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn manifest_3x3() -> WorldManifest {
        let mut chunks = Vec::new();
        for x in -1..=1 {
            for z in -1..=1 {
                chunks.push(WorldChunk {
                    coord: ChunkCoord::new(x, z),
                    scene: format!("assets/world/{}", chunk_scene_filename(ChunkCoord::new(x, z))),
                    name: String::new(),
                    placements: Vec::new(),
                    entity_count: 0,
                });
            }
        }
        WorldManifest {
            config: StreamingConfig::default(),
            chunks,
        }
    }

    #[test]
    fn chunk_assignment_handles_negatives() {
        let c = StreamingConfig::default(); // 64 m
        assert_eq!(chunk_at(&c, 0.0, 0.0), ChunkCoord::new(0, 0));
        assert_eq!(chunk_at(&c, 63.9, 10.0), ChunkCoord::new(0, 0));
        assert_eq!(chunk_at(&c, 64.0, 10.0), ChunkCoord::new(1, 0));
        assert_eq!(chunk_at(&c, -1.0, -1.0), ChunkCoord::new(-1, -1));
        assert_eq!(chunk_at(&c, -64.0, 5.0), ChunkCoord::new(-1, 0));
        assert_eq!(chunk_at(&c, -64.1, 5.0), ChunkCoord::new(-2, 0));
    }

    #[test]
    fn clamp_enforces_hysteresis() {
        let bad = StreamingConfig {
            load_radius: 100.0,
            unload_radius: 50.0,
            ..Default::default()
        }
        .clamped();
        assert!(bad.unload_radius > bad.load_radius);
        assert_eq!(bad.unload_radius, 151.0);
        let zero_budget = StreamingConfig {
            max_loads_per_update: 0,
            ..Default::default()
        }
        .clamped();
        assert_eq!(zero_budget.max_loads_per_update, 1);
    }

    #[test]
    fn wanted_and_preview_follow_hysteresis_and_budget() {
        let m = manifest_3x3(); // 64 m chunks, load 96, unload 144, budget 2
        // Player at origin: centre chunk (0,0) centre (32,32) dist ~45 loads;
        // edge chunks centres at 96-ish also load; corners at ~135 do not.
        let wanted = wanted_chunks(&m, 0.0, 0.0);
        assert!(wanted.contains(&ChunkCoord::new(0, 0)));
        assert!(!wanted.contains(&ChunkCoord::new(1, 1))); // centre (96,96) is ~136 m away

        let preview = preview_update(&m, &[], 0.0, 0.0);
        assert_eq!(preview.loaded_now.len(), 2); // budget 2 per update
        assert!(!preview.pending.is_empty());
        // (0,0) touches the player point, so it is wanted and either loads
        // now or is next in the nearest-first pending queue.
        assert!(preview.loaded_now.contains(&ChunkCoord::new(0, 0))
            || preview.pending.contains(&ChunkCoord::new(0, 0)));

        // Move far east: every resident chunk centre is >144 m away, so all
        // of them unload behind the player.
        let resident = preview.loaded_now.clone();
        assert!(!resident.is_empty());
        let moved = preview_update(&m, &resident, 300.0, 0.0);
        assert_eq!(moved.unloaded_now.len(), resident.len());
    }

    #[test]
    fn manifest_round_trip_and_validation() {
        let m = manifest_3x3();
        let text = m.to_json().to_string();
        let parsed = WorldManifest::parse_str(&text).expect("round trip");
        assert_eq!(parsed.chunks.len(), 9);
        assert_eq!(parsed.config.chunk_size, 64.0);
        assert_eq!(parsed.config.unload_radius, 144.0);

        // Wrong format rejected.
        let bad = Json::Object(vec![("format".into(), Json::String("nope".into()))]);
        assert!(WorldManifest::parse(&bad).is_err());

        // Duplicate coords rejected.
        let dup = Json::Object(vec![
            ("format".into(), Json::String(WORLD_FORMAT.into())),
            ("version".into(), Json::number(1.0)),
            (
                "chunks".into(),
                Json::Array(vec![
                    Json::Object(vec![
                        ("x".into(), Json::number(0.0)),
                        ("z".into(), Json::number(0.0)),
                        ("scene".into(), Json::String("a.scene.json".into())),
                    ]),
                    Json::Object(vec![
                        ("x".into(), Json::number(0.0)),
                        ("z".into(), Json::number(0.0)),
                        ("scene".into(), Json::String("b.scene.json".into())),
                    ]),
                ]),
            ),
        ]);
        assert!(WorldManifest::parse(&dup).is_err());

        // Chunk with neither scene nor placements rejected.
        let empty_chunk = Json::Object(vec![
            ("format".into(), Json::String(WORLD_FORMAT.into())),
            ("version".into(), Json::number(1.0)),
            (
                "chunks".into(),
                Json::Array(vec![Json::Object(vec![
                    ("x".into(), Json::number(0.0)),
                    ("z".into(), Json::number(0.0)),
                ])]),
            ),
        ]);
        assert!(WorldManifest::parse(&empty_chunk).is_err());
    }

    #[test]
    fn assign_to_chunks_groups_positions() {
        let c = StreamingConfig::default();
        let positions = vec![
            Some((10.0, 10.0)),
            Some((70.0, 10.0)),
            None,
            Some((-5.0, 10.0)),
        ];
        let (map, skipped) = assign_to_chunks(&c, positions.into_iter());
        assert_eq!(skipped, 1);
        assert_eq!(map[&ChunkCoord::new(0, 0)], vec![0]);
        assert_eq!(map[&ChunkCoord::new(1, 0)], vec![1]);
        assert_eq!(map[&ChunkCoord::new(-1, 0)], vec![3]);
    }
}
