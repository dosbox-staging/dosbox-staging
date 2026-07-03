// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_RENDER_FRAME_DIRTY_TRACKER_H
#define DOSBOX_RENDER_FRAME_DIRTY_TRACKER_H

#include <algorithm>
#include <limits>

// A range of frame rows, inclusive on both ends. `last` is set to
// `FrameDirtyTracker::WholeFrameRows` when the whole frame is affected, so
// always clamp it to the height of the frame.
struct RowSpan {
	int first = 0;
	int last  = 0;
};

// Keeps track of what needs to be updated when the emulated video output
// changes, so we don't copy and upload identical frames over and over again.
//
// Every frame goes through three stages on its way to the screen, and each
// stage has its own copy of the frame:
//
//   1. Current source frame (`Render::curr_source`) -- The emulated video card
//      draws into this line by line during scanout via `RENDER_DrawLine()`.
//      While a scanout is in progress, it contains a mix of lines from the new
//      and the previous frame.
//
//   2. Latched frame (`Render::last_complete_source`) -- A snapshot of the
//      current source frame and the palette taken at the end of a completed
//      scanout in `RENDER_EndUpdate()`. Taking the snapshot is called
//      "latching". This is always a complete frame, so it's safe to read at
//      any time.
//
//   3. Uploaded frame -- The render backend's own copy of the latched frame
//      (e.g., an OpenGL texture), updated in `RENDER_MaybeUploadFrame()`.
//      This is what's shown on the screen.
//
// The tracker tells you which of the two copy operations are due:
//
//   - `IsDirty()` -- The current source frame or the palette has changed since
//     the last latched frame (1 -> 2 is due). Check this at the end of a
//     completed scanout, and call `MarkLatched()` after latching the frame.
//
//   - `IsUploadPending()` -- The render backend doesn't have the last latched
//     frame yet (2 -> 3 is due). Check this before presenting a frame, and
//     call `MarkUploaded()` after a successful upload.
//
// The tracker also tells you which rows need to be copied, so small changes
// (e.g., a blinking text mode cursor) don't require processing the whole frame:
//
//   - `GetDirtyRowSpan()` -- The rows that have changed since the last latched
//     frame. The span grows with every changed row until the frame is latched.
//
//   - `GetPendingUploadRowSpan()` -- The rows the render backend doesn't have
//     yet. Latching a frame adds its dirty rows to this span, and uploading
//     clears it. If several frames are latched before the next upload, the span
//     covers the changes of all of them.
//
// Aborted scanouts need no special handling: don't latch the frame and don't
// call anything on the tracker. It's important that the frame stays dirty in
// this case. The lines drawn before the abort are already in the current
// source frame, so if the next scanout draws the same lines again, they won't
// be detected as changes. If aborting cleared the dirty flag, those lines
// would never get latched, and the screen would be stuck showing the old
// frame.
//
class FrameDirtyTracker {
public:
	static constexpr int WholeFrameRows = std::numeric_limits<int>::max();

	bool IsDirty() const
	{
		return is_dirty;
	}

	// Only meaningful if `IsDirty()` is true.
	RowSpan GetDirtyRowSpan() const
	{
		return dirty_span;
	}

	bool IsUploadPending() const
	{
		return is_upload_pending;
	}

	// Only meaningful if `IsUploadPending()` is true.
	RowSpan GetPendingUploadRowSpan() const
	{
		return pending_upload_span;
	}

	// Call when a row of the current source frame has changed.
	void MarkRowDirty(const int row)
	{
		is_dirty = true;

		dirty_span.first = std::min(dirty_span.first, row);
		dirty_span.last  = std::max(dirty_span.last, row);
	}

	// Call when something has changed that can affect the whole frame
	// (e.g., the palette in indexed colour modes).
	void MarkDirty()
	{
		is_dirty   = true;
		dirty_span = {0, WholeFrameRows};
	}

	// Call after latching a completed frame.
	void MarkLatched()
	{
		is_dirty          = false;
		is_upload_pending = true;

		pending_upload_span.first = std::min(pending_upload_span.first,
		                                     dirty_span.first);

		pending_upload_span.last = std::max(pending_upload_span.last,
		                                    dirty_span.last);

		dirty_span = EmptySpan;
	}

	// Call after the render backend has uploaded the latched frame.
	void MarkUploaded()
	{
		is_upload_pending   = false;
		pending_upload_span = EmptySpan;
	}

	// Call when the frame must be redrawn even if its content hasn't
	// changed (e.g., when the window needs repainting, or the output size
	// has changed). The last latched frame gets uploaded again without
	// waiting for a new one, and the next completed frame will be latched
	// and uploaded unconditionally.
	void ForceRedraw()
	{
		is_dirty          = true;
		is_upload_pending = true;

		dirty_span          = {0, WholeFrameRows};
		pending_upload_span = {0, WholeFrameRows};
	}

private:
	// `first` is greater than `last`, so the first marked row always starts
	// a new span
	static constexpr RowSpan EmptySpan = {WholeFrameRows, -1};

	bool is_dirty          = false;
	bool is_upload_pending = false;

	RowSpan dirty_span          = EmptySpan;
	RowSpan pending_upload_span = EmptySpan;
};

#endif // DOSBOX_RENDER_FRAME_DIRTY_TRACKER_H
