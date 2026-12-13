/*
 * AudioToMidiProgressWindow.cpp - the "Audio to MIDI" menu item and the window
 *                                 of an audio-to-MIDI transcription job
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
 */

#include "AudioToMidiProgressWindow.h"

#include <QAction>
#include <QMenu>

#include "PathUtil.h"
#include "SampleClip.h"
#include "StemSplitProgressWindow.h"
#include "TranscribeJob.h"

namespace lmms::gui
{

AudioToMidiProgressWindow::AudioToMidiProgressWindow(ai::TranscribeJob* job,
	QWidget* parent)
	: SidecarProgressWindow(tr("Audio to MIDI"), parent, Form::CancelOnly)
{
	adoptJob(job);
}

void AudioToMidiProgressWindow::addAudioToMidiAction(QMenu* menu, SampleClip* clip,
	QWidget* parent)
{
	if (!menu)
	{
		return;
	}
	// The item is there even when it cannot be used, so that the user sees it
	// exists, and until it is triggered nothing happens. Which clip can be
	// transcribed is the very question the "Split stems" item asks.
	QAction* action = menu->addAction(tr("Audio to MIDI"));
	action->setEnabled(StemSplitProgressWindow::canSplitStems(clip));
	// Every trigger starts a job and opens a window of its own - a window whose
	// job was already given up is never brought back. So this item is not the
	// base's addMenuAction(), which keeps one window per item.
	QObject::connect(action, &QAction::triggered, menu,
		[clip, parent]() { startAudioToMidi(clip, parent); });
}

AudioToMidiProgressWindow* AudioToMidiProgressWindow::startAudioToMidi(
	SampleClip* clip, QWidget* parent)
{
	// The clip is asked before the port: a clip that cannot be transcribed gets
	// neither a job nor a window, whatever the environment says. A clip stores its
	// sample file shortened ("prefix:path"); the sidecar wants the file itself.
	if (!StemSplitProgressWindow::canSplitStems(clip))
	{
		return nullptr;
	}
	const QString audioFile = PathUtil::toAbsolute(clip->sampleFile());

	// The base's own port rule, read again here and never kept, so that the two
	// sidecar items of one clip want the same sidecar. `port` starts at 0 because
	// a refusal leaves it exactly as it was.
	int port = 0;
	ai::TranscribeJob* job = aiSidecarPort(&port)
		? new ai::TranscribeJob(port, audioFile)
		: nullptr;

	auto window = new AudioToMidiProgressWindow(job, parent);
	if (!job)
	{
		window->showFailure(tr("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
	}
	// On screen before the job is started: the first request keeps processing
	// events. The job keeps its own poll interval and its own deadline.
	window->openOrRaise();
	if (job)
	{
		job->start();
	}
	return window;
}

} // namespace lmms::gui
