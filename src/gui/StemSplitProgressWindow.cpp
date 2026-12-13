/*
 * StemSplitProgressWindow.cpp - implementation of the stem-split progress
 *                               window and of the sample clip's "Split stems"
 *                               context-menu item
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

#include "StemSplitProgressWindow.h"

#include <QAction>
#include <QLabel>
#include <QMenu>
#include <QPushButton>

#include "PathUtil.h"
#include "SampleClip.h"
#include "StemSplitJob.h"

namespace lmms::gui
{


namespace
{

//! Job timeout of a split started from a clip, in milliseconds - one hour.
//! Measured on 2026-11-30: Demucs on the CPU needs more than 466 s for a
//! 180 s song, already past the job's 300000 ms default. The sidecar gives
//! its own jobs 1800 s, so a job that is genuinely stuck ends first with the
//! sidecar's own message - this deadline only catches what the sidecar does
//! not.
constexpr int splitStemsJobTimeoutMs = 3600000;

} // namespace


StemSplitProgressWindow::StemSplitProgressWindow(ai::StemSplitJob* job, QWidget* parent)
	: SidecarProgressWindow(tr("Split stems"), parent)
{
	// A split has no steps to name and nothing to start by hand - it is under
	// way before this window is on screen - so this window shows neither the
	// step line nor the Start button the base gives every job window. Both are
	// destroyed here, and their members are cleared with them, so that nothing
	// of them is left in the window or in its layout: what the user sees are the
	// percent line, the error line and the one Cancel button. QLabel and
	// QPushButton are included above for exactly this - deleting them has to
	// know what it deletes, or the layout keeps a box that no longer holds a
	// widget at all.
	delete m_stepLabel;
	m_stepLabel = nullptr;
	delete m_startButton;
	m_startButton = nullptr;

	adoptJob(job);
}


bool StemSplitProgressWindow::canSplitStems(SampleClip* clip)
{
	// There has to be a file for the sidecar to read, and there has to be
	// audio in it: a clip with only sample data in memory has no file, and a
	// clip whose file holds nothing has nothing to split.
	return clip != nullptr
		&& !clip->sampleFile().isEmpty()
		&& clip->sampleLength() != 0;
}


void StemSplitProgressWindow::addSplitStemsAction(QMenu* menu, SampleClip* clip, QWidget* parent)
{
	if (!menu)
	{
		return;
	}

	// The item is there even when it cannot be used, so that the user sees it
	// exists, and until it is triggered nothing at all happens: no job, no
	// window, no request. Every trigger starts a split of its own - unlike the
	// base's one-window-per-item helper, which a second trigger would only
	// bring back to the front.
	QAction* action = menu->addAction(tr("Split stems"));
	action->setEnabled(canSplitStems(clip));
	QObject::connect(action, &QAction::triggered, menu,
		[clip, parent]() { startStemSplit(clip, parent); });
}


StemSplitProgressWindow* StemSplitProgressWindow::startStemSplit(SampleClip* clip,
	QWidget* parent)
{
	// The clip is asked before the port: a clip that cannot be split gets
	// neither a job nor a window, whatever the environment says.
	if (!canSplitStems(clip))
	{
		return nullptr;
	}

	// A clip stores its sample file shortened ("prefix:path"); the sidecar only
	// understands the file itself.
	const QString audioFile = PathUtil::toAbsolute(clip->sampleFile());

	int port = 0;
	ai::StemSplitJob* job = aiSidecarPort(&port)
		? new ai::StemSplitJob(port, audioFile)
		: nullptr;

	auto window = new StemSplitProgressWindow(job, parent);
	// The one place this clip is remembered: the mute belongs to "the user
	// started this split for this clip", so nothing else ever sets it.
	window->m_splitClip = clip;
	if (!job)
	{
		window->showFailure(tr("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
	}

	// On screen before the job is started: the first request keeps processing
	// events, so the window has to be there while that happens.
	window->show();
	if (job)
	{
		// A normal song takes the sidecar far longer than the job's default
		// timeout, so the deadline has to be in place before start() - it is
		// counted from start() and checked before every status request. The
		// poll interval stays at the job's default.
		job->setJobTimeout(splitStemsJobTimeoutMs);
		job->start();
	}
	return window;
}


void StemSplitProgressWindow::jobFinished(int tracks)
{
	// The stems are in the song by now; the base is what ends this window's
	// work with the job and takes the window off screen again.
	SidecarProgressWindow::jobFinished(tracks);

	// Only a split that actually brought tracks mutes anything, and only the
	// clip this window was started for - a window built by hand knows no clip,
	// and a clip (or a whole track) the user deleted meanwhile is null here.
	// setMuted() is the clip's own model and journals the old value itself, so
	// one undo takes the mute back; a clip that was muted already stays as it
	// is and journals nothing.
	if (tracks >= 1 && m_splitClip != nullptr)
	{
		m_splitClip->setMuted(true);
	}
}


} // namespace lmms::gui
