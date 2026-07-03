// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_RENDER_FRAME_DIRTY_TRACKER_H
#define DOSBOX_RENDER_FRAME_DIRTY_TRACKER_H

// Keeps track of what needs to be updated when the emulated video output
// changes, so we don't copy and upload identical frames over and over again.
//
// Every frame goes through three stages on its way to the screen, and each
// stage has its own copy of the frame:
//
//   1. Source cache (`Render::scale.cache`) -- The scaler's line cache, used
//      for detecting changed lines. It's filled line by line during scanout,
//      so while a scanout is in progress, it contains a mix of lines from the
//      new and the previous frame.
//
//   2. Latched frame (`Render::last_complete_source`) -- A snapshot of the
//      source cache and the palette taken at the end of a completed scanout
//      in `RENDER_EndUpdate()`. Taking the snapshot is called "latching".
//      This is always a complete frame, so it's safe to read at any time.
//
//   3. Uploaded frame -- The render backend's own copy of the latched frame
//      (e.g., an OpenGL texture). This is what's shown on the screen.
//
// The tracker tells you which of the two copy operations are due:
//
//   - `IsDirty()` -- The source cache or the palette has changed since the
//     last latched frame (1 -> 2 is due). Check this at the end of a
//     completed scanout, and call `MarkLatched()` after latching the frame.
//
//   - `IsUploadPending()` -- The render backend doesn't have the last latched
//     frame yet (2 -> 3 is due). Check this before presenting a frame, and
//     call `MarkUploaded()` after a successful upload.
//
// The upload side is not in use yet; for now, it's the scaler that updates the
// render backend's copy of the frame.
//
// Aborted scanouts need no special handling: don't latch the frame and don't
// call anything on the tracker. It's important that the frame stays dirty in
// this case. The lines drawn before the abort are already in the source
// cache, so if the next scanout draws the same lines again, they won't be
// detected as changes. If aborting cleared the dirty flag, those lines would
// never get latched, and the screen would be stuck showing the old frame.
//
class FrameDirtyTracker {
public:
	bool IsDirty() const
	{
		return is_dirty;
	}

	bool IsUploadPending() const
	{
		return is_upload_pending;
	}

	// Call when a line in the source cache or the palette has changed.
	void MarkDirty()
	{
		is_dirty = true;
	}

	// Call after latching a completed frame.
	void MarkLatched()
	{
		is_dirty          = false;
		is_upload_pending = true;
	}

	// Call after the render backend has uploaded the latched frame.
	void MarkUploaded()
	{
		is_upload_pending = false;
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
	}

private:
	bool is_dirty          = false;
	bool is_upload_pending = false;
};

#endif // DOSBOX_RENDER_FRAME_DIRTY_TRACKER_H
