//! The `turi` adapter — the only file in the IDE that would talk to the `turi`
//! rendering core.
//!
//! ## Why this is a trait and not a dependency
//!
//! There is no published `turi` crate: the only Rust project under that name is
//! a terminal-UI library, and no wgpu-class rendering core ships as `turi`
//! today. Adding `turi = "…"` to `Cargo.toml` would break `cargo fetch` for
//! everyone, so instead the editor declares the *contract* it needs and keeps
//! the implementation on the far side of one trait:
//!
//! * [`TuriSurface`] is what we require from a render core: a surface size, an
//!   imported viewport texture per ring slot, batch submission, present and
//!   repaint scheduling. That is the whole surface area — deliberately small,
//!   because every additional requirement is a reason the core cannot be
//!   replaced.
//! * [`TuriCore`] is the editor-side half: it turns a [`FramePlan`] into batches,
//!   tracks submit statistics and maps repaint hints onto the core's wakeups.
//!
//! When `turi` (or any other core) exists with a real API, the work is one
//! `impl TuriSurface for TuriRenderer` in this file. Nothing in `app`, `panels`,
//! `studio` or `neon-core` changes — that confinement is the whole point.
//!
//! ## Assumptions to verify against the real core
//!
//! 1. The core exposes (or accepts) its `wgpu` device, so the engine can render
//!    into textures the core can sample without a copy.
//! 2. Textures written by another queue are importable as sampled images.
//! 3. Batches are submitted as data; the core owns pipeline state and batching
//!    internals, so the editor never issues individual draw calls.
//! 4. Frame production is caller-driven, so [`super::RepaintScheduler`] decides
//!    the cadence.
//!
//! If (1) or (2) is false the embedded viewport degrades to readback, which is
//! the one thing this design cannot absorb.

use std::time::Duration;

use super::{batches, FramePlan, RenderCore, RepaintHint, SubmitStats};

/// The rendering core the IDE is presented through.
///
/// All four assumptions above live here; nothing else in the crate knows that a
/// render core exists.
pub trait TuriSurface {
    /// Backend handle for a viewport frame, e.g. a texture view.
    type Texture;

    /// Surface size in physical pixels.
    fn size(&self) -> (u32, u32);

    /// Resizes the swapchain.
    fn resize(&mut self, size: (u32, u32));

    /// The imported texture for a viewport ring slot, ready to be sampled.
    fn viewport_texture(&mut self, slot: usize) -> Self::Texture;

    /// Binds a viewport texture for the next submit.
    fn import_texture(&mut self, texture: Self::Texture);

    /// Submits batches in order and returns the draw calls actually issued.
    fn submit_batches(&mut self, batches: &[super::Batch]) -> u32;

    /// Presents the submitted frame.
    fn present(&mut self);

    /// Asks the core to wake the editor: `None` means "never, until input".
    fn request_repaint(&mut self, after: Option<Duration>);
}

/// The editor's side of the seam: a [`RenderCore`] over any [`TuriSurface`].
#[derive(Debug)]
pub struct TuriCore<T: TuriSurface> {
    surface: T,
    size: (u32, u32),
    last: SubmitStats,
}

impl<T: TuriSurface> TuriCore<T> {
    /// Wraps a surface that has already been created and sized.
    pub fn new(surface: T) -> Self {
        let size = surface.size();
        Self {
            surface,
            size,
            last: SubmitStats::default(),
        }
    }

    /// The wrapped surface, for backend-specific work such as device loss.
    pub fn surface(&self) -> &T {
        &self.surface
    }

    /// The wrapped surface, mutably.
    pub fn surface_mut(&mut self) -> &mut T {
        &mut self.surface
    }

    /// Statistics from the last submit.
    pub fn last_stats(&self) -> SubmitStats {
        self.last
    }
}

impl<T: TuriSurface> RenderCore for TuriCore<T> {
    fn resize(&mut self, size: (u32, u32)) {
        if size != self.size {
            self.surface.resize(size);
            self.size = size;
        }
    }

    fn submit(&mut self, plan: &FramePlan) -> SubmitStats {
        self.resize(plan.size);
        if let Some(stamp) = plan.viewport {
            let texture = self.surface.viewport_texture(stamp.slot);
            self.surface.import_texture(texture);
        }
        let batches = batches(&plan.quads);
        let draw_calls = self.surface.submit_batches(&batches);
        let stats = SubmitStats {
            draw_calls,
            damage_rects: if plan.full_redraw { 0 } else { plan.damage.len() },
            full_redraw: plan.full_redraw,
            viewport_stale: plan.viewport_stale,
        };
        self.last = stats;
        stats
    }

    fn present(&mut self) {
        self.surface.present();
    }

    fn request_repaint(&mut self, hint: RepaintHint) {
        let after = match hint {
            RepaintHint::Now => Some(Duration::ZERO),
            RepaintHint::After(delay) => Some(delay),
            RepaintHint::Idle => None,
        };
        self.surface.request_repaint(after);
    }
}

/// A headless [`TuriSurface`]: records what would have been submitted.
///
/// Two uses, both real: the `--smoke-test` path exercises the presentation seam
/// with no window server (so CI proves it on Linux and Windows before an archive
/// is published), and the editor can start in a detached state before the real
/// surface exists — the frame policy does not care who consumes its plans.
#[derive(Debug)]
pub struct DetachedSurface {
    size: (u32, u32),
    imported: Option<usize>,
    batches: Vec<super::Batch>,
    draws: u32,
    presents: u32,
    wakeup: Option<Option<Duration>>,
}

impl DetachedSurface {
    /// A detached surface at `size` pixels.
    pub fn new(size: (u32, u32)) -> Self {
        Self {
            size,
            imported: None,
            batches: Vec::new(),
            draws: 0,
            presents: 0,
            wakeup: None,
        }
    }

    /// Batches from the last submit.
    pub fn batches(&self) -> &[super::Batch] {
        &self.batches
    }

    /// Ring slot of the last imported viewport texture.
    pub fn imported(&self) -> Option<usize> {
        self.imported
    }

    /// Draw calls issued by the last submit.
    pub fn draws(&self) -> u32 {
        self.draws
    }

    /// Frames presented.
    pub fn presents(&self) -> u32 {
        self.presents
    }

    /// The last repaint request: outer `None` means no request yet.
    pub fn wakeup(&self) -> Option<Option<Duration>> {
        self.wakeup
    }
}

impl TuriSurface for DetachedSurface {
    type Texture = usize;

    fn size(&self) -> (u32, u32) {
        self.size
    }

    fn resize(&mut self, size: (u32, u32)) {
        self.size = size;
    }

    fn viewport_texture(&mut self, slot: usize) -> usize {
        slot
    }

    fn import_texture(&mut self, texture: usize) {
        self.imported = Some(texture);
    }

    fn submit_batches(&mut self, batches: &[super::Batch]) -> u32 {
        self.batches = batches.to_vec();
        self.draws = batches.len() as u32;
        self.draws
    }

    fn present(&mut self) {
        self.presents += 1;
    }

    fn request_repaint(&mut self, after: Option<Duration>) {
        self.wakeup = Some(after);
    }
}

#[cfg(test)]
mod tests {
    use super::super::{Layer, Quad, Rect, Stamp, ViewportRing};
    use super::*;

    #[derive(Debug, Default)]
    struct FakeSurface {
        size: (u32, u32),
        resizes: usize,
        imported: Option<u32>,
        submitted: Vec<super::super::Batch>,
        draws: u32,
        presents: usize,
        wakeup: Option<Option<Duration>>,
    }

    impl TuriSurface for FakeSurface {
        type Texture = u32;

        fn size(&self) -> (u32, u32) {
            self.size
        }

        fn resize(&mut self, size: (u32, u32)) {
            self.size = size;
            self.resizes += 1;
        }

        fn viewport_texture(&mut self, slot: usize) -> u32 {
            slot as u32
        }

        fn import_texture(&mut self, texture: u32) {
            self.imported = Some(texture);
        }

        fn submit_batches(&mut self, batches: &[super::super::Batch]) -> u32 {
            self.submitted = batches.to_vec();
            self.draws = batches.len() as u32;
            self.draws
        }

        fn present(&mut self) {
            self.presents += 1;
        }

        fn request_repaint(&mut self, after: Option<Duration>) {
            self.wakeup = Some(after);
        }
    }

    fn plan(quads: Vec<Quad>, viewport: Option<Stamp>) -> FramePlan {
        FramePlan {
            size: (1440, 900),
            damage: vec![Rect::new(0, 0, 100, 20)],
            full_redraw: false,
            quads,
            viewport,
            viewport_stale: false,
        }
    }

    #[test]
    fn submits_batches_and_reports_stats() {
        let mut core = TuriCore::new(FakeSurface::default());
        let quads = vec![
            Quad {
                layer: Layer::Chrome,
                atlas: 0,
            },
            Quad {
                layer: Layer::Chrome,
                atlas: 0,
            },
            Quad {
                layer: Layer::Floating,
                atlas: 1,
            },
        ];
        let stats = core.submit(&plan(quads, None));
        assert_eq!(stats.draw_calls, 2);
        assert_eq!(stats.damage_rects, 1);
        assert!(!stats.viewport_stale);
        assert!(stats.within_budget());
        assert_eq!(core.last_stats(), stats);
        assert_eq!(core.surface().presents, 0);
        core.present();
        assert_eq!(core.surface().presents, 1);
    }

    #[test]
    fn imports_the_published_viewport_frame() {
        let mut ring = ViewportRing::new();
        let slot = ring.publish(1.5);
        let stamp = ring.acquire().expect("published frame");
        let mut core = TuriCore::new(FakeSurface::default());
        core.submit(&plan(Vec::new(), Some(stamp)));
        assert_eq!(core.surface().imported, Some(slot as u32));
    }

    #[test]
    fn resizes_only_when_the_size_changes() {
        let mut core = TuriCore::new(FakeSurface::default());
        core.resize((1440, 900));
        assert_eq!(core.surface().resizes, 1);
        core.resize((1440, 900));
        assert_eq!(core.surface().resizes, 1, "same size must not reconfigure");
        core.submit(&plan(Vec::new(), None));
        assert_eq!(core.surface().size, (1440, 900));
    }

    #[test]
    fn detached_surface_records_a_frame_without_a_gpu() {
        let mut core = TuriCore::new(DetachedSurface::new((800, 600)));
        let mut plan = plan(
            vec![
                Quad {
                    layer: Layer::Chrome,
                    atlas: 0,
                },
                Quad {
                    layer: Layer::Chrome,
                    atlas: 3,
                },
            ],
            None,
        );
        plan.size = (800, 600);
        let stats = core.submit(&plan);
        assert_eq!(stats.draw_calls, 2);
        core.present();
        assert_eq!(core.surface().draws(), 2);
        assert_eq!(core.surface().batches().len(), 2);
        assert_eq!(core.surface().presents(), 1);
        assert_eq!(core.surface().imported(), None);
    }

    #[test]
    fn repaint_hints_map_onto_core_wakeups() {
        let mut core = TuriCore::new(FakeSurface::default());
        core.request_repaint(RepaintHint::Idle);
        assert_eq!(core.surface().wakeup, Some(None));
        core.request_repaint(RepaintHint::Now);
        assert_eq!(core.surface().wakeup, Some(Some(Duration::ZERO)));
        core.request_repaint(RepaintHint::After(Duration::from_millis(500)));
        assert_eq!(
            core.surface().wakeup,
            Some(Some(Duration::from_millis(500)))
        );
    }
}
