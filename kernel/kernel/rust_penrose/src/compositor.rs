//! Windowland's compositor half.
//!
//! `codeos.rs` owns layout decisions; this module owns the frame boundary.
//! One `compose_frame()` call composites every X11 surface and then lets the
//! HyperDE shell paint chrome over the result.  The Qt desktop uses that as
//! its only per-frame presentation call, so Windowland owns the event →
//! layout → composite → chrome order.

use core::ffi::c_void;

extern "C" {
    /// Commit one full desktop frame through the C bridge.
    ///
    /// Handles surface damage, z-order sorting, framebuffer flush, and the
    /// shell-overlay paint pass.  `wm` may be null if the caller only wants
    /// the X11 chrome without a Qt window manager.
    fn prs_compose_frame(wm: *mut c_void);

    /// Returns the number of microseconds elapsed since the last call, or 0
    /// on the first call.  Used by the frame-pacing path in `codeos.rs`.
    fn prs_frame_elapsed_us() -> u64;
}

/// Statistics gathered across recent frames, exposed for debugging.
#[derive(Debug, Default, Clone, Copy)]
pub struct FrameStats {
    /// How many frames have been composited since boot.
    pub total_frames: u64,
    /// Elapsed time (µs) of the last frame.
    pub last_frame_us: u64,
    /// Maximum single-frame elapsed time seen so far (µs).
    pub peak_frame_us: u64,
}

/// Global frame statistics, updated on every `compose_frame` call.
/// Wrapped in an `UnsafeCell` equivalent: accessed only from the single
/// desktop thread that calls `windowland_frame`.
static mut FRAME_STATS: FrameStats = FrameStats {
    total_frames: 0,
    last_frame_us: 0,
    peak_frame_us: 0,
};

/// Commit one complete desktop frame after layout has been applied.
///
/// The bridge handles surface damage, z-order and the framebuffer flush, then
/// paints the shell overlay. Rust owns *when* that happens so the desktop loop
/// has a single compositor entry point instead of poking `xs_present()` or the
/// shell painter directly.
///
/// # Safety
/// Must be called only from the single desktop/compositor thread.
pub fn compose_frame(wm: *mut c_void) {
    unsafe {
        prs_compose_frame(wm);

        let elapsed = prs_frame_elapsed_us();
        let stats = &mut FRAME_STATS;
        stats.total_frames += 1;
        stats.last_frame_us = elapsed;
        if elapsed > stats.peak_frame_us {
            stats.peak_frame_us = elapsed;
        }
    }
}

/// Return a copy of the accumulated frame statistics.
///
/// # Safety
/// Must be called from the same thread as `compose_frame`.
pub unsafe fn frame_stats() -> FrameStats {
    FRAME_STATS
}
