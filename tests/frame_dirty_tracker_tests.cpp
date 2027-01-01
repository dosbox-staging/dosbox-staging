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

TEST(FrameDirtyTracker, RowMarksAccumulateIntoTheDirtySpan)
{
	FrameDirtyTracker tracker = {};

	tracker.MarkRowDirty(42);
	tracker.MarkRowDirty(7);
	tracker.MarkRowDirty(13);

	EXPECT_TRUE(tracker.IsDirty());
	EXPECT_EQ(tracker.GetDirtyRowSpan().first, 7);
	EXPECT_EQ(tracker.GetDirtyRowSpan().last, 42);
}

TEST(FrameDirtyTracker, PaletteChangeDirtiesTheWholeFrame)
{
	FrameDirtyTracker tracker = {};

	tracker.MarkRowDirty(100);
	tracker.MarkDirty();

	EXPECT_EQ(tracker.GetDirtyRowSpan().first, 0);
	EXPECT_EQ(tracker.GetDirtyRowSpan().last, FrameDirtyTracker::WholeFrameRows);
}

TEST(FrameDirtyTracker, LatchingMovesTheDirtySpanToThePendingUpload)
{
	FrameDirtyTracker tracker = {};

	tracker.MarkRowDirty(10);
	tracker.MarkRowDirty(20);
	tracker.MarkLatched();

	EXPECT_EQ(tracker.GetPendingUploadRowSpan().first, 10);
	EXPECT_EQ(tracker.GetPendingUploadRowSpan().last, 20);

	// The dirty span starts fresh: rows marked after latching must not
	// widen the pending upload span
	tracker.MarkRowDirty(500);

	EXPECT_EQ(tracker.GetPendingUploadRowSpan().first, 10);
	EXPECT_EQ(tracker.GetPendingUploadRowSpan().last, 20);
	EXPECT_EQ(tracker.GetDirtyRowSpan().first, 500);
	EXPECT_EQ(tracker.GetDirtyRowSpan().last, 500);
}

TEST(FrameDirtyTracker, UnpresentedLatchesUnionTheirPendingSpans)
{
	// Presents can lag the DOS rate: when a second frame is latched
	// before the first was uploaded, the upload must cover both.
	FrameDirtyTracker tracker = {};

	tracker.MarkRowDirty(10);
	tracker.MarkLatched();

	tracker.MarkRowDirty(300);
	tracker.MarkLatched();

	EXPECT_EQ(tracker.GetPendingUploadRowSpan().first, 10);
	EXPECT_EQ(tracker.GetPendingUploadRowSpan().last, 300);
}

TEST(FrameDirtyTracker, UploadingClearsThePendingSpan)
{
	FrameDirtyTracker tracker = {};

	tracker.MarkRowDirty(10);
	tracker.MarkLatched();
	tracker.MarkUploaded();

	tracker.MarkRowDirty(200);
	tracker.MarkLatched();

	// Only the new frame's rows are pending, not the already-uploaded
	// ones
	EXPECT_EQ(tracker.GetPendingUploadRowSpan().first, 200);
	EXPECT_EQ(tracker.GetPendingUploadRowSpan().last, 200);
}

TEST(FrameDirtyTracker, SpanSurvivesAbortedScanouts)
{
	// Same rule as for the dirty flag: the aborted rows are already in the
	// current source frame, so they must stay in the dirty span until a
	// completed frame is latched.
	FrameDirtyTracker tracker = {};

	tracker.MarkRowDirty(50);

	// ... scanout aborts here (nothing to call) ...

	tracker.MarkRowDirty(60);
	tracker.MarkLatched();

	EXPECT_EQ(tracker.GetPendingUploadRowSpan().first, 50);
	EXPECT_EQ(tracker.GetPendingUploadRowSpan().last, 60);
}

TEST(FrameDirtyTracker, ForceRedrawMarksTheWholeFrame)
{
	FrameDirtyTracker tracker = {};

	// Start with the last latched frame already uploaded
	tracker.MarkRowDirty(10);
	tracker.MarkLatched();
	tracker.MarkUploaded();

	tracker.ForceRedraw();

	EXPECT_EQ(tracker.GetPendingUploadRowSpan().first, 0);
	EXPECT_EQ(tracker.GetPendingUploadRowSpan().last,
	          FrameDirtyTracker::WholeFrameRows);

	EXPECT_EQ(tracker.GetDirtyRowSpan().first, 0);
	EXPECT_EQ(tracker.GetDirtyRowSpan().last, FrameDirtyTracker::WholeFrameRows);
}

} // namespace
