//! The IDE's presentation seam — the single place that talks to a render core.
//!
//! Everything the editor needs from a GPU render core is behind one trait,
//! [`RenderCore`], and the only adapter that speaks to an external renderer is
//! [`turi`], which is confined to this module tree. The point is deliberate
//! confinement: swapping the presentation core (the headless Turi adapter) must
//! touch one directory, not the editor's model, commands or panels.
//!
//! The module is also where the frame policy lives, because that policy is what
//! decides whether the editor is fast:
//!
//! * [`RepaintScheduler`] decides *when* a frame is worth producing at all, so an
//!   idle editor burns no frames and a cursor blink costs one damage rect every
//!   500 ms instead of a 60 Hz repaint loop.
//! * [`DamageTracker`] merges per-widget invalidation into a handful of rects
//!   and promotes to a full redraw only when merging stops paying off.
//! * [`ViewportRing`] owns the embedded game's frame handoff: a fixed ring of
//!   textures, never a queue, so a slow engine drops stale frames instead of
//!   adding latency, and a dynamic-resolution ladder keeps it inside budget.
//!
//! None of this touches the engine or the shared model crate, and none of it
//! needs a GPU to test — the policy is pure data, so CI covers it headlessly.

pub mod turi;

use std::collections::BTreeMap;
use std::time::{Duration, Instant};

/// A rectangle in physical pixels, top-left origin.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Rect {
    /// Left edge.
    pub x: i32,
    /// Top edge.
    pub y: i32,
    /// Width in pixels.
    pub w: i32,
    /// Height in pixels.
    pub h: i32,
}

impl Rect {
    /// Builds a rectangle, clamping negative extents to zero.
    pub fn new(x: i32, y: i32, w: i32, h: i32) -> Self {
        Self {
            x,
            y,
            w: w.max(0),
            h: h.max(0),
        }
    }

    /// Pixel area.
    pub fn area(&self) -> i64 {
        i64::from(self.w) * i64::from(self.h)
    }

    /// `true` when the rectangle covers no pixels.
    pub fn is_empty(&self) -> bool {
        self.w == 0 || self.h == 0
    }

    /// Right edge (exclusive).
    pub fn right(&self) -> i32 {
        self.x + self.w
    }

    /// Bottom edge (exclusive).
    pub fn bottom(&self) -> i32 {
        self.y + self.h
    }

    /// Smallest rectangle covering both inputs.
    pub fn union(&self, other: &Self) -> Self {
        let x = self.x.min(other.x);
        let y = self.y.min(other.y);
        let right = self.right().max(other.right());
        let bottom = self.bottom().max(other.bottom());
        Self::new(x, y, right - x, bottom - y)
    }

    /// `true` when the rectangles share at least one pixel.
    pub fn overlaps(&self, other: &Self) -> bool {
        self.x < other.right()
            && other.x < self.right()
            && self.y < other.bottom()
            && other.y < self.bottom()
    }

    /// The rectangle grown by one pixel on every side.
    fn grown(&self) -> Self {
        Self::new(self.x - 1, self.y - 1, self.w + 2, self.h + 2)
    }

    /// `true` when the rectangles touch or overlap, so merging them is free.
    pub fn touches(&self, other: &Self) -> bool {
        self.grown().overlaps(other)
    }

    /// Extra pixels a merge would have to paint.
    fn merge_cost(a: &Self, b: &Self) -> i64 {
        a.union(b).area() - a.area() - b.area()
    }
}

/// Which layer of the window a cached draw carries.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Layer {
    /// Dock, panels, editor text, status bar.
    Chrome,
    /// The embedded game viewport's quad.
    Viewport,
    /// Palette, modals, popovers.
    Floating,
    /// Drag ghosts and hover previews; never focused.
    Ghost,
}

/// A batched quad as the render core will receive it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Quad {
    /// Layer the quad is painted into.
    pub layer: Layer,
    /// Texture-atlas page the quad samples.
    pub atlas: u16,
}

/// One batch of quads that share a pipeline, atlas page and layer.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Batch {
    /// Layer.
    pub layer: Layer,
    /// Atlas page.
    pub atlas: u16,
    /// Quads in this batch.
    pub quads: usize,
}

/// Everything the render core needs for one frame.
#[derive(Clone, Debug, Default)]
pub struct FramePlan {
    /// Surface size in physical pixels.
    pub size: (u32, u32),
    /// Damage rectangles, already merged; empty means "everything".
    pub damage: Vec<Rect>,
    /// `true` when the frame must clear and repaint the whole window.
    pub full_redraw: bool,
    /// Batched quads in paint order.
    pub quads: Vec<Quad>,
    /// The viewport frame to composite, when one is available.
    pub viewport: Option<Stamp>,
    /// `true` when the composited viewport frame is not the newest one.
    pub viewport_stale: bool,
}

/// What a submit actually cost.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SubmitStats {
    /// Draw calls issued.
    pub draw_calls: u32,
    /// Damage rectangles submitted.
    pub damage_rects: usize,
    /// Whether the frame repainted everything.
    pub full_redraw: bool,
    /// Whether the viewport frame was older than the newest available.
    pub viewport_stale: bool,
}

impl SubmitStats {
    /// `true` when the frame stayed inside the chrome draw-call budget.
    pub fn within_budget(&self) -> bool {
        self.draw_calls <= DRAW_CALL_BUDGET
    }
}

/// Chrome draw-call budget for one window at 1440p.
pub const DRAW_CALL_BUDGET: u32 = 60;

/// When the next frame is worth producing.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RepaintHint {
    /// Produce a frame as soon as possible.
    Now,
    /// Produce a frame after this long; otherwise stay asleep.
    After(Duration),
    /// Nothing to do; do not schedule a frame.
    Idle,
}

/// A reason a frame might be needed.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Interest {
    /// The user typed, clicked, scrolled or moved the pointer.
    Input,
    /// A transition, hover animation or scroll easing is in flight.
    Animation,
    /// An AI stream is delivering tokens.
    Stream,
    /// The game viewport is playing.
    Viewport,
    /// The caret is blinking.
    CursorBlink,
}

/// Interval between caret blink phases.
pub const BLINK_PERIOD: Duration = Duration::from_millis(500);

/// Decides when the next frame happens, and — more importantly — when it does not.
#[derive(Debug, Default)]
pub struct RepaintScheduler {
    due: Vec<Instant>,
    streaming: bool,
    viewport_playing: bool,
}

impl RepaintScheduler {
    /// A scheduler with nothing pending: the editor starts asleep.
    pub fn new() -> Self {
        Self::default()
    }

    /// Records that something happened which needs the screen updated.
    pub fn note(&mut self, interest: Interest, now: Instant) {
        match interest {
            Interest::Input => self.due.push(now),
            Interest::Animation => self.due.push(now),
            Interest::Stream => self.streaming = true,
            Interest::Viewport => self.viewport_playing = true,
            Interest::CursorBlink => self.due.push(now + BLINK_PERIOD),
        }
    }

    /// Stops a continuous interest, e.g. when a stream finishes or play pauses.
    pub fn clear(&mut self, interest: Interest) {
        match interest {
            Interest::Stream => self.streaming = false,
            Interest::Viewport => self.viewport_playing = false,
            Interest::Input | Interest::Animation | Interest::CursorBlink => {}
        }
    }

    /// Drops every pending wakeup, e.g. when the window is hidden.
    pub fn clear_all(&mut self) {
        self.due.clear();
        self.streaming = false;
        self.viewport_playing = false;
    }

    /// What to do at `now`. Due wakeups are consumed; the rest are preserved.
    pub fn hint(&mut self, now: Instant) -> RepaintHint {
        if self.streaming || self.viewport_playing {
            return RepaintHint::Now;
        }
        let due = self.due.iter().any(|deadline| *deadline <= now);
        if due {
            self.due.retain(|deadline| *deadline > now);
            return RepaintHint::Now;
        }
        match self.due.iter().min() {
            Some(deadline) => RepaintHint::After(deadline.saturating_duration_since(now)),
            None => RepaintHint::Idle,
        }
    }

    /// `true` when the editor would produce frames back to back.
    pub fn is_continuous(&self) -> bool {
        self.streaming || self.viewport_playing
    }
}

/// Merges per-widget invalidation into as few rectangles as it can justify.
#[derive(Debug)]
pub struct DamageTracker {
    rects: Vec<Rect>,
    screen: Rect,
    max_rects: usize,
    promote_ratio: f32,
}

/// How many damage rectangles a frame may carry before merging is pointless.
pub const MAX_DAMAGE_RECTS: usize = 8;

impl DamageTracker {
    /// A tracker for a window of `screen` pixels.
    pub fn new(screen: Rect) -> Self {
        Self {
            rects: Vec::new(),
            screen,
            max_rects: MAX_DAMAGE_RECTS,
            promote_ratio: 0.6,
        }
    }

    /// Overrides the number of rectangles kept before merging (tests, tuning).
    pub fn with_max_rects(mut self, max_rects: usize) -> Self {
        self.max_rects = max_rects.max(1);
        self
    }

    /// The window rectangle, which the tracker follows across resizes.
    pub fn resize(&mut self, screen: Rect) {
        self.screen = screen;
        self.rects.clear();
    }

    /// Invalidates a region.
    pub fn add(&mut self, rect: Rect) {
        if rect.is_empty() {
            return;
        }
        let mut merged = rect;
        let mut rest = Vec::with_capacity(self.rects.len() + 1);
        for existing in self.rects.drain(..) {
            if existing.touches(&merged) {
                merged = merged.union(&existing);
            } else {
                rest.push(existing);
            }
        }
        // A merge can make the union touch something that did not touch before.
        let mut index = 0;
        while index < rest.len() {
            if rest[index].touches(&merged) {
                merged = merged.union(&rest.remove(index));
                index = 0;
            } else {
                index += 1;
            }
        }
        rest.push(merged);
        while rest.len() > self.max_rects {
            let (i, j) = Self::cheapest_pair(&rest);
            let union = rest[i].union(&rest[j]);
            let keep = i.min(j);
            let drop = i.max(j);
            rest[keep] = union;
            rest.remove(drop);
        }
        self.rects = rest;
    }

    /// Index pair whose merge wastes the fewest pixels.
    fn cheapest_pair(rects: &[Rect]) -> (usize, usize) {
        let mut best = (0, 1.min(rects.len().saturating_sub(1)));
        let mut cost = i64::MAX;
        for i in 0..rects.len() {
            for j in (i + 1)..rects.len() {
                let candidate = Rect::merge_cost(&rects[i], &rects[j]);
                if candidate < cost {
                    cost = candidate;
                    best = (i, j);
                }
            }
        }
        best
    }

    /// The merged rectangles.
    pub fn rects(&self) -> &[Rect] {
        &self.rects
    }

    /// Fraction of the window the damage covers.
    pub fn coverage(&self) -> f32 {
        if self.screen.area() == 0 {
            return 0.0;
        }
        let painted: i64 = self.rects.iter().map(Rect::area).sum();
        (painted as f32 / self.screen.area() as f32).clamp(0.0, 1.0)
    }

    /// `true` when the frame should repaint the whole window instead.
    pub fn needs_full_redraw(&self) -> bool {
        self.rects.is_empty() || self.coverage() >= self.promote_ratio
    }

    /// Empties the tracker after a frame has consumed it.
    pub fn clear(&mut self) {
        self.rects.clear();
    }
}

/// A published viewport frame, as the compositor sees it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Stamp {
    /// Monotonic frame number.
    pub frame: u64,
    /// Simulation time in seconds.
    pub sim_time: f32,
    /// Ring slot holding the texture.
    pub slot: usize,
}

/// Textures in the viewport ring. Three is the smallest count that lets the
/// engine write, the GPU read and the compositor sample without waiting.
pub const RING_SLOTS: usize = 3;

/// Engine frame-time budget before dynamic resolution kicks in.
pub const VIEWPORT_BUDGET: f32 = 0.008;
/// Floor of the dynamic-resolution ladder.
pub const MIN_RENDER_SCALE: f32 = 0.5;

/// The embedded viewport's frame handoff.
///
/// A ring, never a queue: if the compositor has not consumed the previous frame,
/// publishing a new one overwrites it. Memory stays constant and latency never
/// accumulates, at the cost of visible staleness that the status bar reports.
#[derive(Debug)]
pub struct ViewportRing {
    slots: [Option<Stamp>; RING_SLOTS],
    published: u64,
    consumed: u64,
    dropped: u64,
    next_slot: usize,
    frame_time: f32,
    scale: f32,
    good_frames: u32,
}

impl Default for ViewportRing {
    fn default() -> Self {
        Self::new()
    }
}

impl ViewportRing {
    /// An empty ring at full resolution.
    pub fn new() -> Self {
        Self {
            slots: [None; RING_SLOTS],
            published: 0,
            consumed: 0,
            dropped: 0,
            next_slot: 0,
            frame_time: 0.0,
            scale: 1.0,
            good_frames: 0,
        }
    }

    /// Publishes a finished engine frame and returns the slot it landed in.
    pub fn publish(&mut self, sim_time: f32) -> usize {
        self.published += 1;
        let slot = self.next_slot;
        self.next_slot = (self.next_slot + 1) % RING_SLOTS;
        self.slots[slot] = Some(Stamp {
            frame: self.published,
            sim_time,
            slot,
        });
        slot
    }

    /// The newest published frame, consumed or not.
    pub fn latest(&self) -> Option<Stamp> {
        self.slots.iter().flatten().copied().max_by_key(|stamp| stamp.frame)
    }

    /// The newest frame not yet composited, marked consumed.
    ///
    /// Every frame published since the last acquire but superseded by the newest
    /// one counts as dropped: the compositor never showed it, and pretending
    /// otherwise hides exactly the stall the ring exists to make visible.
    pub fn acquire(&mut self) -> Option<Stamp> {
        let newest = self.latest()?;
        if newest.frame <= self.consumed {
            return None;
        }
        self.dropped += (newest.frame - self.consumed - 1).min(self.published);
        self.consumed = newest.frame;
        Some(newest)
    }

    /// Frames the engine produced that the compositor never showed.
    pub fn dropped(&self) -> u64 {
        self.dropped
    }

    /// Frames published but not yet composited.
    pub fn pending(&self) -> u64 {
        self.published.saturating_sub(self.consumed)
    }

    /// Current internal resolution scale.
    pub fn scale(&self) -> f32 {
        self.scale
    }

    /// Last engine frame time in seconds.
    pub fn frame_time(&self) -> f32 {
        self.frame_time
    }

    /// Feeds one engine frame time in; returns a new scale when the ladder moved.
    ///
    /// Over budget drops the scale a quarter immediately; thirty consecutive
    /// frames under half budget climb back. Downgrade fast, upgrade slow is the
    /// standard asymmetry: a hitch is visible, a marginally soft frame is not.
    pub fn note_frame_time(&mut self, seconds: f32) -> Option<f32> {
        self.frame_time = seconds;
        if seconds > VIEWPORT_BUDGET {
            self.good_frames = 0;
            if self.scale > MIN_RENDER_SCALE {
                self.scale = (self.scale - 0.25).max(MIN_RENDER_SCALE);
                return Some(self.scale);
            }
            return None;
        }
        if seconds < VIEWPORT_BUDGET * 0.5 {
            self.good_frames += 1;
            if self.good_frames >= 30 && self.scale < 1.0 {
                self.scale = (self.scale + 0.25).min(1.0);
                self.good_frames = 0;
                return Some(self.scale);
            }
        } else {
            self.good_frames = 0;
        }
        None
    }
}

/// What the editor needs from a render core.
pub trait RenderCore {
    /// Resizes the surface.
    fn resize(&mut self, size: (u32, u32));
    /// Submits one frame.
    fn submit(&mut self, plan: &FramePlan) -> SubmitStats;
    /// Presents the submitted frame.
    fn present(&mut self);
    /// Asks the core to wake the editor when the hint comes due.
    fn request_repaint(&mut self, hint: RepaintHint);
}

/// Groups quads into batches by `(layer, atlas)`.
///
/// Deterministic ordering matters: a stable batch order keeps frame traces
/// comparable across runs, which is what makes the draw-call budget testable.
pub fn batches(quads: &[Quad]) -> Vec<Batch> {
    let Some(first) = quads.first() else {
        return Vec::new();
    };
    // A single atlas on one layer needs no map or sorting.
    if quads[1..]
        .iter()
        .all(|quad| quad.layer == first.layer && quad.atlas == first.atlas)
    {
        return vec![Batch {
            layer: first.layer,
            atlas: first.atlas,
            quads: quads.len(),
        }];
    }

    let mut grouped: BTreeMap<(Layer, u16), usize> = BTreeMap::new();
    for quad in quads {
        *grouped.entry((quad.layer, quad.atlas)).or_insert(0) += 1;
    }
    grouped
        .into_iter()
        .map(|((layer, atlas), quads)| Batch {
            layer,
            atlas,
            quads,
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn overlapping_damage_merges_into_one_rect() {
        let mut tracker = DamageTracker::new(Rect::new(0, 0, 1280, 720));
        tracker.add(Rect::new(10, 10, 100, 20));
        tracker.add(Rect::new(20, 20, 100, 20));
        assert_eq!(tracker.rects().len(), 1);
        let merged = tracker.rects()[0];
        assert_eq!((merged.x, merged.y), (10, 10));
        assert_eq!((merged.right(), merged.bottom()), (120, 40));
    }

    #[test]
    fn distant_damage_stays_separate() {
        let mut tracker = DamageTracker::new(Rect::new(0, 0, 1280, 720));
        tracker.add(Rect::new(0, 0, 10, 10));
        tracker.add(Rect::new(600, 400, 10, 10));
        assert_eq!(tracker.rects().len(), 2);
        assert!(!tracker.needs_full_redraw());
    }

    #[test]
    fn a_caret_blink_is_one_small_rect() {
        let mut tracker = DamageTracker::new(Rect::new(0, 0, 1440, 900));
        tracker.add(Rect::new(320, 400, 2, 20));
        assert_eq!(tracker.rects().len(), 1);
        assert!(tracker.coverage() < 0.001);
        assert!(!tracker.needs_full_redraw());
    }

    #[test]
    fn damage_is_capped_and_promotes_to_full_redraw() {
        let mut tracker = DamageTracker::new(Rect::new(0, 0, 100, 100)).with_max_rects(3);
        for index in 0..20 {
            tracker.add(Rect::new(index, index, 80, 80));
        }
        assert!(tracker.rects().len() <= 3);
        assert!(tracker.needs_full_redraw());
    }

    #[test]
    fn empty_tracker_means_nothing_to_paint() {
        let tracker = DamageTracker::new(Rect::new(0, 0, 100, 100));
        assert!(tracker.rects().is_empty());
        assert!(tracker.needs_full_redraw());
        assert_eq!(tracker.coverage(), 0.0);
    }

    #[test]
    fn idle_editor_schedules_no_frames() {
        let mut scheduler = RepaintScheduler::new();
        let now = Instant::now();
        assert_eq!(scheduler.hint(now), RepaintHint::Idle);
    }

    #[test]
    fn input_asks_for_a_frame_immediately() {
        let mut scheduler = RepaintScheduler::new();
        let now = Instant::now();
        scheduler.note(Interest::Input, now);
        assert_eq!(scheduler.hint(now), RepaintHint::Now);
        assert_eq!(scheduler.hint(now), RepaintHint::Idle);
    }

    #[test]
    fn blink_sleeps_a_whole_period_then_wakes() {
        let mut scheduler = RepaintScheduler::new();
        let now = Instant::now();
        scheduler.note(Interest::CursorBlink, now);
        match scheduler.hint(now) {
            RepaintHint::After(delay) => assert!(delay >= BLINK_PERIOD - Duration::from_millis(1)),
            other => panic!("expected a delayed repaint, got {other:?}"),
        }
        assert_eq!(scheduler.hint(now + BLINK_PERIOD), RepaintHint::Now);
    }

    #[test]
    fn streaming_and_play_are_continuous_until_cleared() {
        let mut scheduler = RepaintScheduler::new();
        let now = Instant::now();
        scheduler.note(Interest::Stream, now);
        assert!(scheduler.is_continuous());
        assert_eq!(scheduler.hint(now), RepaintHint::Now);
        scheduler.clear(Interest::Stream);
        assert!(!scheduler.is_continuous());
        assert_eq!(scheduler.hint(now), RepaintHint::Idle);
    }

    #[test]
    fn publishing_without_consuming_drops_frames() {
        let mut ring = ViewportRing::new();
        assert_eq!(ring.acquire(), None);
        ring.publish(0.0);
        let first = ring.acquire().expect("first frame");
        assert_eq!(first.frame, 1);
        ring.publish(0.02);
        ring.publish(0.04);
        let newest = ring.acquire().expect("newest frame");
        assert_eq!(newest.frame, 3);
        assert_eq!(ring.dropped(), 1);
        assert_eq!(ring.pending(), 0);
        assert_eq!(ring.acquire(), None);
    }

    #[test]
    fn ring_slots_stay_within_the_ring() {
        let mut ring = ViewportRing::new();
        for _ in 0..10 {
            let slot = ring.publish(0.0);
            assert!(slot < RING_SLOTS);
        }
        assert_eq!(ring.latest().map(|stamp| stamp.frame), Some(10));
    }

    #[test]
    fn resolution_ladder_falls_fast_and_climbs_slowly() {
        let mut ring = ViewportRing::new();
        assert_eq!(ring.note_frame_time(0.020), Some(0.75));
        assert_eq!(ring.note_frame_time(0.020), Some(0.5));
        assert_eq!(ring.note_frame_time(0.020), None, "already at the floor");
        for _ in 0..29 {
            ring.note_frame_time(0.002);
        }
        assert_eq!(ring.scale(), MIN_RENDER_SCALE);
        assert_eq!(ring.note_frame_time(0.002), Some(0.75));
    }

    #[test]
    fn batching_collapses_by_layer_and_atlas() {
        let mut quads = Vec::new();
        for index in 0..500 {
            quads.push(Quad {
                layer: Layer::Chrome,
                atlas: 0,
            });
            if index % 10 == 0 {
                quads.push(Quad {
                    layer: Layer::Chrome,
                    atlas: 1,
                });
            }
        }
        let batches = batches(&quads);
        assert_eq!(batches.len(), 2);
        assert!(batches.iter().all(|batch| batch.layer == Layer::Chrome));
        let total: usize = batches.iter().map(|batch| batch.quads).sum();
        assert_eq!(total, quads.len());
    }

    #[test]
    fn a_dense_frame_fits_the_draw_call_budget() {
        let mut quads = Vec::new();
        for layer in [Layer::Chrome, Layer::Viewport, Layer::Floating] {
            for atlas in 0..3u16 {
                for _ in 0..200 {
                    quads.push(Quad { layer, atlas });
                }
            }
        }
        let stats = SubmitStats {
            draw_calls: batches(&quads).len() as u32,
            damage_rects: 4,
            full_redraw: false,
            viewport_stale: false,
        };
        assert_eq!(stats.draw_calls, 9);
        assert!(stats.within_budget());
    }
}
