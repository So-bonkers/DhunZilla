/*
 * StemSplitProgressWindow.h - the small non-modal window of one stem-splitting
 *                             job, and the "Split stems" item of a sample
 *                             clip's context menu that starts such a job
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_STEM_SPLIT_PROGRESS_WINDOW_H
#define LMMS_STEM_SPLIT_PROGRESS_WINDOW_H

#include <QPointer>

#include "SidecarProgressWindow.h"
#include "lmms_export.h"

// Forward declaration of the Qt class on purpose outside namespace lmms: inside
// it it would shadow the real one in every translation unit that includes this
// header.
class QMenu;

namespace lmms
{

class SampleClip;

namespace ai
{

class StemSplitJob;

} // namespace ai

namespace gui
{

/*!
	\brief The one visible half of a stem split: what the job reports while it
		runs, and a way out.

	`Split stems` in a sample clip's context menu starts an
	ai::StemSplitJob for the clip's sample file and opens this window; the job
	itself does everything else, including adding the stem tracks it produced.
	The window only shows what the job reports - a single percent line, one
	error line and a Cancel button - and stops listening as soon as the user
	cancels, closes the window or the job is done.

	Every window rule that is not stem splitting - its own non-modal window next
	to its parent, its two lines, its one Cancel button, taking over the job and
	the one way that job is let go of - is SidecarProgressWindow's and is not
	copied here. This window has no step line and no Start button, so it
	destroys those two widgets of the base again; what is left is exactly the
	window this split has always shown.

	`startStemSplit()` remembers the clip the split was started for, and once
	the job has added its stem tracks the window mutes that one clip, so that
	the original loop is not heard under its own stems. Only a clip started
	this way is ever muted - and only when tracks actually arrived. A clip the
	user deleted meanwhile (or a deleted track) simply leaves nothing to mute.
*/
class LMMS_EXPORT StemSplitProgressWindow : public SidecarProgressWindow
{
	Q_OBJECT

public:
	//! Takes ownership of `job`, which becomes a child of the window. A null
	//! `job` is legal: the window then only shows an error.
	StemSplitProgressWindow( ai::StemSplitJob* job, QWidget* parent = nullptr );

	//! Whether this clip has the audio a split needs: a sample file that is
	//! not empty and carries audio.
	static bool canSplitStems( SampleClip* clip );
	//! Adds the one "Split stems" item to `menu`; triggering it is what starts
	//! the split, adding it does nothing.
	static void addSplitStemsAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	//! Starts the job of `clip` and returns its visible window, or nullptr for
	//! a clip that cannot be split.
	static StemSplitProgressWindow* startStemSplit( SampleClip* clip, QWidget* parent );

public slots:
	//! The job is over and its stem tracks are in the song: the window lets go
	//! of it, hides itself and mutes the clip the split was started for - but
	//! only when `tracks` says at least one track arrived.
	void jobFinished( int tracks ) override;

private:
	//! The clip this window was started for, set by `startStemSplit()` alone. A
	//! QPointer because the user can delete that clip - or its whole track -
	//! while the job is still running, and then there is simply nothing to
	//! mute. A window built by hand knows no clip.
	QPointer<SampleClip> m_splitClip;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_STEM_SPLIT_PROGRESS_WINDOW_H
