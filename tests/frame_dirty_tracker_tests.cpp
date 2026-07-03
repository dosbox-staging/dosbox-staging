// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "gui/render/frame_dirty_tracker.h"

#include <gtest/gtest.h>

namespace {

TEST(FrameDirtyTracker, StartsCleanWithNoUploadPending)
{
	FrameDirtyTracker tracker = {};

	EXPECT_FALSE(tracker.IsDirty());
	EXPECT_FALSE(tracker.IsUploadPending());
}

TEST(FrameDirtyTracker, LineOrPaletteChangeMarksDirty)
{
	FrameDirtyTracker tracker = {};

	tracker.MarkDirty();

	EXPECT_TRUE(tracker.IsDirty());

	// No upload is pending until the frame is latched
	EXPECT_FALSE(tracker.IsUploadPending());
}

TEST(FrameDirtyTracker, DirtySurvivesAbortedScanouts)
{
	// There is deliberately NO method to call for an aborted scanout: its
	// lines are already in the current source frame, so the frame must stay
	// dirty until a completed frame is latched.
	FrameDirtyTracker tracker = {};

	tracker.MarkDirty();

	// ... scanout aborts here (nothing to call) ...

	EXPECT_TRUE(tracker.IsDirty());
}

TEST(FrameDirtyTracker, LatchingClearsDirtyAndMakesUploadPending)
{
	FrameDirtyTracker tracker = {};

	tracker.MarkDirty();
	tracker.MarkLatched();

	EXPECT_FALSE(tracker.IsDirty());
	EXPECT_TRUE(tracker.IsUploadPending());
}

TEST(FrameDirtyTracker, UploadingClearsUploadPending)
{
	FrameDirtyTracker tracker = {};

	tracker.MarkDirty();
	tracker.MarkLatched();
	tracker.MarkUploaded();

	EXPECT_FALSE(tracker.IsUploadPending());

	// The next latched frame makes the upload pending again
	tracker.MarkDirty();
	tracker.MarkLatched();

	EXPECT_TRUE(tracker.IsUploadPending());
}

TEST(FrameDirtyTracker, ForceRedrawMakesDirtyAndUploadPending)
{
	FrameDirtyTracker tracker = {};

	// Start with the last latched frame already uploaded
	tracker.MarkDirty();
	tracker.MarkLatched();
	tracker.MarkUploaded();

	// A forced redraw must upload the already latched frame again, even
	// if no new frame has been latched since
	tracker.ForceRedraw();

	EXPECT_TRUE(tracker.IsDirty());
	EXPECT_TRUE(tracker.IsUploadPending());

	// The next completed frame goes through the normal cycle
	tracker.MarkLatched();
	EXPECT_TRUE(tracker.IsUploadPending());

	tracker.MarkUploaded();
	EXPECT_FALSE(tracker.IsUploadPending());
}

} // namespace
