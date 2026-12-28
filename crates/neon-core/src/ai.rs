//! Deterministic AI system: grid A* navigation, line-of-sight vision checks,
//! multi-role behavior state machines, and local separation steering.

use std::cmp::Ordering;
use std::collections::{BinaryHeap, HashMap};

use crate::character::CharacterKind;
use crate::game::{Block, Pickup};
use crate::viewport::Vec3;

/// High-level archetype driving an AI agent's behavior tree.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AiRole {
    /// Walks between waypoints; alerts & pursues when spotting the player.
    Patrol,
    /// Relentlessly hunts the player using A* navigation around obstacles.
    Chaser,
    /// Loyal ally that follows the player and orbits nearby when idle.
    Companion,
    /// Seeks out the nearest uncollected pickup using A*.
    Collector,
}

impl AiRole {
    /// All roles in UI order.
    pub const ALL: [AiRole; 4] = [
        AiRole::Patrol,
        AiRole::Chaser,
        AiRole::Companion,
        AiRole::Collector,
    ];

    /// Stable CLI/JSON key.
    pub fn as_str(self) -> &'static str {
        match self {
            AiRole::Patrol => "patrol",
            AiRole::Chaser => "chaser",
            AiRole::Companion => "companion",
            AiRole::Collector => "collector",
        }
    }

    /// UI label.
    pub fn label(self) -> &'static str {
        match self {
            AiRole::Patrol => "Patrol Guard",
            AiRole::Chaser => "Chaser",
            AiRole::Companion => "Companion",
            AiRole::Collector => "Collector",
        }
    }

    /// Parses a role name.
    pub fn parse(name: &str) -> Option<Self> {
        let s: String = name
            .chars()
            .filter(|c| !matches!(c, ' ' | '-' | '_'))
            .map(|c| c.to_ascii_lowercase())
            .collect();
        match s.as_str() {
            "patrol" | "guard" => Some(AiRole::Patrol),
            "chaser" | "hunter" | "enemy" => Some(AiRole::Chaser),
            "companion" | "ally" | "follow" => Some(AiRole::Companion),
            "collector" | "gatherer" | "scout" => Some(AiRole::Collector),
            _ => None,
        }
    }

    /// Default character archetype paired with this role.
    pub fn default_character(self) -> CharacterKind {
        match self {
            AiRole::Patrol => CharacterKind::Knight,
            AiRole::Chaser => CharacterKind::Bot,
            AiRole::Companion => CharacterKind::Wisp,
            AiRole::Collector => CharacterKind::Runner,
        }
    }
}

/// Awareness level of an AI agent.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AlertState {
    /// Normal routine.
    Calm,
    /// Saw player recently or investigating last known spot.
    Suspicious,
    /// Active pursuit / engaged.
    Alert,
}

impl AlertState {
    /// Short HUD label.
    pub fn as_str(self) -> &'static str {
        match self {
            AlertState::Calm => "calm",
            AlertState::Suspicious => "suspicious",
            AlertState::Alert => "alert",
        }
    }

    /// Accent tint communicating alertness visually on the character.
    pub fn tint(self, role: AiRole) -> [f32; 3] {
        match (role, self) {
            (AiRole::Companion, _) => [0.55, 0.50, 1.0],
            (AiRole::Collector, _) => [0.22, 0.95, 0.72],
            (_, AlertState::Alert) => [1.0, 0.24, 0.24],
            (_, AlertState::Suspicious) => [1.0, 0.72, 0.16],
            (AiRole::Chaser, _) => [0.98, 0.36, 0.36],
            (AiRole::Patrol, _) => [0.95, 0.74, 0.26],
        }
    }
}

/// Blueprint used to spawn an AI agent inside a level.
#[derive(Clone, Debug, PartialEq)]
pub struct AiSpawn {
    /// Display name.
    pub name: String,
    /// Behavior archetype.
    pub role: AiRole,
    /// Visual character rig.
    pub character: CharacterKind,
    /// Initial body centre position.
    pub position: Vec3,
    /// Optional patrol waypoints.
    pub waypoints: Vec<Vec3>,
}

/// Active AI agent ticked inside the simulation loop.
#[derive(Clone, Debug)]
pub struct AiAgent {
    /// Display name.
    pub name: String,
    /// Behavior role.
    pub role: AiRole,
    /// Visual character rig.
    pub character: CharacterKind,
    /// World body centre position.
    pub position: Vec3,
    /// Current horizontal velocity.
    pub velocity: Vec3,
    /// Facing yaw in radians (`0` faces `-Z`).
    pub yaw: f32,
    /// Movement speed in units/s.
    pub speed: f32,
    /// Vision detection range.
    pub sight_range: f32,
    /// Current awareness state.
    pub alert: AlertState,
    /// Last known target position (for investigating after losing LOS).
    pub last_seen: Option<Vec3>,
    /// Patrol waypoints.
    pub waypoints: Vec<Vec3>,
    /// Active patrol index.
    waypoint_index: usize,
    /// Cached A* path waypoints.
    path: Vec<Vec3>,
    /// Seconds until next repath.
    repath_timer: f32,
    /// Seconds remaining before alertness decays.
    alert_timer: f32,
    /// Animation phase accumulator.
    pub anim_time: f32,
}

impl AiAgent {
    /// Constructs a new agent from a spawn descriptor.
    pub fn from_spawn(spawn: &AiSpawn) -> Self {
        let (speed, sight_range) = match spawn.role {
            AiRole::Patrol => (3.2, 9.5),
            AiRole::Chaser => (3.9, 14.0),
            AiRole::Companion => (5.2, 18.0),
            AiRole::Collector => (4.2, 22.0),
        };
        let waypoints = if spawn.waypoints.is_empty() {
            vec![spawn.position]
        } else {
            spawn.waypoints.clone()
        };
        Self {
            name: spawn.name.clone(),
            role: spawn.role,
            character: spawn.character,
            position: spawn.position,
            velocity: Vec3::default(),
            yaw: 0.0,
            speed,
            sight_range,
            alert: AlertState::Calm,
            last_seen: None,
            waypoints,
            waypoint_index: 0,
            path: Vec::new(),
            repath_timer: 0.0,
            alert_timer: 0.0,
            anim_time: 0.0,
        }
    }

    /// Normalised movement speed for animation blending.
    pub fn speed_ratio(&self) -> f32 {
        (self.velocity.x.hypot(self.velocity.z) / self.speed.max(0.1)).clamp(0.0, 1.5)
    }

    /// Compact HUD badge string.
    pub fn status_badge(&self) -> String {
        format!("{} [{}]", self.name, self.alert.as_str())
    }
}

/// 2D obstacle grid supporting octile A* pathfinding and line-of-sight tests.
#[derive(Clone, Debug)]
pub struct NavGrid {
    origin_x: f32,
    origin_z: f32,
    cell: f32,
    width: i32,
    height: i32,
    blocked: Vec<bool>,
}

impl NavGrid {
    /// Builds a navigation grid covering `[-half_extent, +half_extent]` on X/Z.
    pub fn build(blocks: &[Block], half_extent: f32, cell: f32, clearance: f32) -> Self {
        let cell = cell.max(0.4);
        let width = ((half_extent * 2.0) / cell).ceil() as i32;
        let height = width;
        let origin_x = -half_extent;
        let origin_z = -half_extent;
        let mut blocked = vec![false; (width * height) as usize];
        for iz in 0..height {
            for ix in 0..width {
                let wx = origin_x + (ix as f32 + 0.5) * cell;
                let wz = origin_z + (iz as f32 + 0.5) * cell;
                let hit = blocks.iter().any(|b| {
                    let top = b.center.y + b.half.y;
                    top > 0.35
                        && (wx - b.center.x).abs() < b.half.x + clearance
                        && (wz - b.center.z).abs() < b.half.z + clearance
                });
                blocked[(iz * width + ix) as usize] = hit;
            }
        }
        Self {
            origin_x,
            origin_z,
            cell,
            width,
            height,
            blocked,
        }
    }

    fn to_cell(&self, p: Vec3) -> (i32, i32) {
        let ix = ((p.x - self.origin_x) / self.cell).floor() as i32;
        let iz = ((p.z - self.origin_z) / self.cell).floor() as i32;
        (ix.clamp(0, self.width - 1), iz.clamp(0, self.height - 1))
    }

    fn to_world(&self, c: (i32, i32), y: f32) -> Vec3 {
        Vec3::new(
            self.origin_x + (c.0 as f32 + 0.5) * self.cell,
            y,
            self.origin_z + (c.1 as f32 + 0.5) * self.cell,
        )
    }

    fn is_free(&self, ix: i32, iz: i32) -> bool {
        if ix < 0 || iz < 0 || ix >= self.width || iz >= self.height {
            return false;
        }
        !self.blocked[(iz * self.width + ix) as usize]
    }

    fn nearest_free(&self, target: (i32, i32)) -> (i32, i32) {
        if self.is_free(target.0, target.1) {
            return target;
        }
        for radius in 1_i32..=6 {
            for dz in -radius..=radius {
                for dx in -radius..=radius {
                    if dx.abs() != radius && dz.abs() != radius {
                        continue;
                    }
                    if self.is_free(target.0 + dx, target.1 + dz) {
                        return (target.0 + dx, target.1 + dz);
                    }
                }
            }
        }
        target
    }

    /// Computes an octile A* path from `from` to `to`, avoiding blocked cells.
    pub fn find_path(&self, from: Vec3, to: Vec3, y: f32) -> Vec<Vec3> {
        let start = self.nearest_free(self.to_cell(from));
        let goal = self.nearest_free(self.to_cell(to));
        if start == goal {
            return vec![to];
        }

        #[derive(Clone, Copy, PartialEq)]
        struct Open {
            f: f32,
            cell: (i32, i32),
        }
        impl Eq for Open {}
        impl Ord for Open {
            fn cmp(&self, other: &Self) -> Ordering {
                other.f.total_cmp(&self.f)
            }
        }
        impl PartialOrd for Open {
            fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
                Some(self.cmp(other))
            }
        }

        let octile = |a: (i32, i32), b: (i32, i32)| {
            let dx = (a.0 - b.0).abs() as f32;
            let dz = (a.1 - b.1).abs() as f32;
            dx.max(dz) + 0.414_213_5 * dx.min(dz)
        };

        let mut open = BinaryHeap::new();
        let mut g_score: HashMap<(i32, i32), f32> = HashMap::new();
        let mut came_from: HashMap<(i32, i32), (i32, i32)> = HashMap::new();
        open.push(Open {
            f: octile(start, goal),
            cell: start,
        });
        g_score.insert(start, 0.0);

        const DIRS: [(i32, i32, f32); 8] = [
            (1, 0, 1.0),
            (-1, 0, 1.0),
            (0, 1, 1.0),
            (0, -1, 1.0),
            (1, 1, 1.414_213_5),
            (-1, 1, 1.414_213_5),
            (1, -1, 1.414_213_5),
            (-1, -1, 1.414_213_5),
        ];

        let mut best = start;
        let mut best_h = octile(start, goal);
        let mut iterations = 0usize;
        while let Some(current) = open.pop() {
            iterations += 1;
            if current.cell == goal || iterations > 650 {
                best = current.cell;
                break;
            }
            let h = octile(current.cell, goal);
            if h < best_h {
                best = current.cell;
                best_h = h;
            }
            let g_cur = g_score[&current.cell];
            for (dx, dz, cost) in DIRS {
                let next = (current.cell.0 + dx, current.cell.1 + dz);
                if !self.is_free(next.0, next.1) {
                    continue;
                }
                // Prevent squeezing diagonally between touching obstacle corners.
                if dx != 0 && dz != 0 && (!self.is_free(current.cell.0 + dx, current.cell.1) || !self.is_free(current.cell.0, current.cell.1 + dz)) {
                    continue;
                }
                let tentative = g_cur + cost;
                if tentative < *g_score.get(&next).unwrap_or(&f32::INFINITY) {
                    came_from.insert(next, current.cell);
                    g_score.insert(next, tentative);
                    open.push(Open {
                        f: tentative + octile(next, goal),
                        cell: next,
                    });
                }
            }
        }

        let mut cells = Vec::new();
        let mut cursor = best;
        cells.push(cursor);
        while let Some(&prev) = came_from.get(&cursor) {
            cells.push(prev);
            cursor = prev;
        }
        cells.reverse();
        if cells.len() > 1 {
            cells.remove(0);
        }
        let mut out: Vec<Vec3> = cells.into_iter().map(|c| self.to_world(c, y)).collect();
        if best == goal {
            out.push(Vec3::new(to.x, y, to.z));
        }
        out
    }
}

/// Checks whether a horizontal segment between `from` and `to` is unobstructed by `blocks`.
pub fn has_line_of_sight(from: Vec3, to: Vec3, blocks: &[Block]) -> bool {
    let dx = to.x - from.x;
    let dz = to.z - from.z;
    let dist = dx.hypot(dz);
    if dist < 0.05 {
        return true;
    }
    let steps = (dist / 0.45).ceil() as usize;
    for i in 1..steps {
        let t = i as f32 / steps as f32;
        let x = from.x + dx * t;
        let z = from.z + dz * t;
        for b in blocks {
            let top = b.center.y + b.half.y;
            if top > 0.8 && (x - b.center.x).abs() < b.half.x && (z - b.center.z).abs() < b.half.z {
                return false;
            }
        }
    }
    true
}

/// Advances every AI agent using its role behavior tree, A* navigation, LOS checks,
/// and crowd separation steering.
pub fn update_agents(
    agents: &mut [AiAgent],
    nav: &NavGrid,
    blocks: &[Block],
    pickups: &[Pickup],
    player_pos: Vec3,
    dt: f32,
) {
    let dt = dt.clamp(0.0, 0.08);
    let snapshot: Vec<Vec3> = agents.iter().map(|a| a.position).collect();

    for (index, agent) in agents.iter_mut().enumerate() {
        agent.anim_time += dt;
        agent.repath_timer = (agent.repath_timer - dt).max(0.0);
        agent.alert_timer = (agent.alert_timer - dt).max(0.0);

        let to_player_x = player_pos.x - agent.position.x;
        let to_player_z = player_pos.z - agent.position.z;
        let dist_player = to_player_x.hypot(to_player_z);
        let sees_player =
            dist_player <= agent.sight_range && has_line_of_sight(agent.position, player_pos, blocks);

        let mut target = match agent.role {
            AiRole::Patrol => {
                if sees_player {
                    agent.alert = AlertState::Alert;
                    agent.last_seen = Some(player_pos);
                    agent.alert_timer = 4.5;
                    player_pos
                } else if agent.alert_timer > 0.0 {
                    agent.alert = AlertState::Suspicious;
                    agent.last_seen.unwrap_or(agent.waypoints[agent.waypoint_index])
                } else {
                    agent.alert = AlertState::Calm;
                    let wp = agent.waypoints[agent.waypoint_index];
                    if (wp.x - agent.position.x).hypot(wp.z - agent.position.z) < 0.85 {
                        agent.waypoint_index = (agent.waypoint_index + 1) % agent.waypoints.len();
                    }
                    agent.waypoints[agent.waypoint_index]
                }
            }
            AiRole::Chaser => {
                if sees_player || dist_player <= agent.sight_range * 1.15 {
                    agent.alert = AlertState::Alert;
                    agent.last_seen = Some(player_pos);
                    agent.alert_timer = 6.0;
                    player_pos
                } else if agent.alert_timer > 0.0 {
                    agent.alert = AlertState::Suspicious;
                    agent.last_seen.unwrap_or(agent.position)
                } else {
                    agent.alert = AlertState::Calm;
                    agent.waypoints[agent.waypoint_index]
                }
            }
            AiRole::Companion => {
                agent.alert = AlertState::Calm;
                let orbit = agent.anim_time * 0.9 + index as f32 * 2.1;
                Vec3::new(
                    player_pos.x + orbit.cos() * 2.0,
                    agent.position.y,
                    player_pos.z + orbit.sin() * 2.0 + 0.8,
                )
            }
            AiRole::Collector => {
                let nearest = pickups
                    .iter()
                    .filter(|p| !p.taken)
                    .min_by(|a, b| {
                        let da = (a.position.x - agent.position.x).hypot(a.position.z - agent.position.z);
                        let db = (b.position.x - agent.position.x).hypot(b.position.z - agent.position.z);
                        da.total_cmp(&db)
                    });
                match nearest {
                    Some(p) => {
                        agent.alert = AlertState::Calm;
                        p.position
                    }
                    None => {
                        agent.alert = AlertState::Calm;
                        player_pos
                    }
                }
            }
        };

        let goal_dist = (target.x - agent.position.x).hypot(target.z - agent.position.z);

        // Stop slightly outside melee/companion comfort radius.
        let stop_radius = match agent.role {
            AiRole::Companion => 0.75,
            AiRole::Patrol | AiRole::Chaser if agent.alert == AlertState::Alert => 1.05,
            _ => 0.35,
        };

        if agent.repath_timer <= 0.0 || agent.path.is_empty() {
            agent.path = nav.find_path(agent.position, target, agent.position.y);
            agent.repath_timer = if agent.alert == AlertState::Alert { 0.35 } else { 0.75 };
        }
        while let Some(first) = agent.path.first().copied() {
            if (first.x - agent.position.x).hypot(first.z - agent.position.z) < 0.65 {
                agent.path.remove(0);
            } else {
                break;
            }
        }
        if let Some(&next) = agent.path.first() {
            target = next;
        }

        let dir_x = target.x - agent.position.x;
        let dir_z = target.z - agent.position.z;
        let dist = dir_x.hypot(dir_z);

        let mut vx = 0.0f32;
        let mut vz = 0.0f32;
        if goal_dist > stop_radius && dist > 0.05 {
            let speed_mult = match agent.alert {
                AlertState::Alert => 1.25,
                AlertState::Suspicious => 1.0,
                AlertState::Calm => 0.85,
            };
            let s = agent.speed * speed_mult;
            vx = (dir_x / dist) * s;
            vz = (dir_z / dist) * s;
        }

        // Separation force against sibling agents.
        for (other_idx, other_pos) in snapshot.iter().enumerate() {
            if other_idx == index {
                continue;
            }
            let sx = agent.position.x - other_pos.x;
            let sz = agent.position.z - other_pos.z;
            let d = sx.hypot(sz);
            if d > 1e-3 && d < 1.35 {
                let push = (1.35 - d) * 3.0;
                vx += (sx / d) * push;
                vz += (sz / d) * push;
            }
        }

        // Clamp combined speed and slide against obstacles.
        let spd = vx.hypot(vz);
        let max_s = agent.speed * 1.35;
        if spd > max_s {
            vx = vx / spd * max_s;
            vz = vz / spd * max_s;
        }
        agent.velocity = Vec3::new(vx, 0.0, vz);
        let next_x = agent.position.x + vx * dt;
        let next_z = agent.position.z + vz * dt;
        let r = Vec3::new(0.42, 0.85, 0.42);
        if !blocks.iter().any(|b| b.overlaps(Vec3::new(next_x, agent.position.y, agent.position.z), r)) {
            agent.position.x = next_x;
        }
        if !blocks.iter().any(|b| b.overlaps(Vec3::new(agent.position.x, agent.position.y, next_z), r)) {
            agent.position.z = next_z;
        }

        // Smooth facing yaw (0 = -Z).
        if spd > 0.15 {
            let desired_yaw = (-vx).atan2(-vz);
            let mut diff = desired_yaw - agent.yaw;
            while diff > std::f32::consts::PI {
                diff -= std::f32::consts::TAU;
            }
            while diff < -std::f32::consts::PI {
                diff += std::f32::consts::TAU;
            }
            agent.yaw += diff * (dt * 9.0).clamp(0.0, 1.0);
        }
    }
}

/// Compact summary of all active AI agents for the IDE debug HUD.
pub fn summarize_agents(agents: &[AiAgent]) -> String {
    if agents.is_empty() {
        return "AI: none".to_string();
    }
    let items: Vec<String> = agents.iter().map(AiAgent::status_badge).collect();
    format!("AI ({}): {}", agents.len(), items.join(" · "))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn astar_routes_around_a_wall() {
        let wall = vec![Block::new(Vec3::new(0.0, 1.5, 0.0), Vec3::new(3.0, 1.5, 0.6))];
        let nav = NavGrid::build(&wall, 10.0, 0.75, 0.45);
        let path = nav.find_path(Vec3::new(0.0, 0.9, 4.0), Vec3::new(0.0, 0.9, -4.0), 0.9);
        assert!(path.len() >= 4, "expected detour path around wall");
        assert!(
            !has_line_of_sight(Vec3::new(0.0, 0.9, 4.0), Vec3::new(0.0, 0.9, -4.0), &wall),
            "wall must block LOS"
        );
    }

    #[test]
    fn patrol_alerts_and_chases_when_spotting_player() {
        let blocks = Vec::new();
        let nav = NavGrid::build(&blocks, 14.0, 0.75, 0.45);
        let mut agents = vec![AiAgent::from_spawn(&AiSpawn {
            name: "Sentinel".into(),
            role: AiRole::Patrol,
            character: CharacterKind::Knight,
            position: Vec3::new(0.0, 0.9, 0.0),
            waypoints: vec![Vec3::new(-4.0, 0.9, 0.0), Vec3::new(4.0, 0.9, 0.0)],
        })];
        let start_z = agents[0].position.z;
        for _ in 0..30 {
            update_agents(&mut agents, &nav, &blocks, &[], Vec3::new(0.0, 0.9, -5.0), 0.03);
        }
        assert_eq!(agents[0].alert, AlertState::Alert);
        assert!(agents[0].position.z < start_z, "guard must move toward spotted player");
    }
}
