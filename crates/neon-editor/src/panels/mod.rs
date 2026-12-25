//! Immediate-mode painters used inside GPUI `canvas` elements.
//!
//! Both painters receive plain data (no entity borrows) so the closures GPUI
//! stores stay `'static` and the paint path allocates as little as possible.

pub mod code;
pub mod viewport;
